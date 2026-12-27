#include "blur.h"

#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QTimer>
#include <QWindow>
#include <qpa/qplatformwindow_p.h>
#include <cstring>
#include <wayland-client.h>

#include "ext-background-effect-v1-client-protocol.h"

static void onCapabilities(void *data, ext_background_effect_manager_v1 *, uint32_t flags) {
    static_cast<Blur *>(data)->capabilities = flags;
}
static const ext_background_effect_manager_v1_listener managerListener{onCapabilities};

static void onGlobal(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t) {
    auto *blur = static_cast<Blur *>(data);
    if (!std::strcmp(interface, wl_compositor_interface.name)) {
        blur->compositor = static_cast<wl_compositor *>(wl_registry_bind(registry, name, &wl_compositor_interface, 1));
    } else if (!std::strcmp(interface, ext_background_effect_manager_v1_interface.name)) {
        blur->manager = static_cast<ext_background_effect_manager_v1 *>(
            wl_registry_bind(registry, name, &ext_background_effect_manager_v1_interface, 1));
        ext_background_effect_manager_v1_add_listener(blur->manager, &managerListener, blur);
    }
}
static void onGlobalRemove(void *, wl_registry *, uint32_t) {}
static const wl_registry_listener registryListener{onGlobal, onGlobalRemove};

Blur::Blur(QWindow *window) : QObject(window), window_(window) {
    auto *wayland = qApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (!wayland) return;
    display_ = wayland->display();
    // a private queue, so the round trips do not dispatch Qt's own events
    queue_ = wl_display_create_queue(display_);
    auto *wrapper = static_cast<wl_display *>(wl_proxy_create_wrapper(display_));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapper), queue_);
    wl_registry *registry = wl_display_get_registry(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    wl_registry_add_listener(registry, &registryListener, this);
    wl_display_roundtrip_queue(display_, queue_);
    wl_display_roundtrip_queue(display_, queue_);   // capability event follows the bind
    wl_registry_destroy(registry);
    window_->installEventFilter(this);
}

Blur::~Blur() {
    // The connection may already be gone during shutdown; the compositor frees everything then.
}

bool Blur::supported() {
    if (!display_ || !manager) return false;
    wl_display_dispatch_queue_pending(display_, queue_);
    return capabilities & EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR;
}

QString Blur::status() {
    if (!display_) return "Blur needs a Wayland session (this window is not running on Wayland).";
    if (!manager) return "Your compositor does not offer ext-background-effect-v1.";
    if (!supported()) return "Your compositor has ext-background-effect-v1 but blur is switched off in it.";
    return "Blur is supported. It shows through when background transparency is above 0%.";
}

void Blur::setEnabled(bool on) {
    wanted_ = on;
    apply();
}

void Blur::apply() {
    if (!wanted_) {
        if (effect_) drop();
        return;
    }
    if (!supported() || !window_->handle()) return;
    auto *native = window_->nativeInterface<QNativeInterface::Private::QWaylandWindow>();
    wl_surface *surface = native ? native->surface() : nullptr;
    if (!surface || effect_) return;
    effect_ = ext_background_effect_manager_v1_get_background_effect(manager, surface);
    // oversized on purpose: the compositor clips it to the window, so resizing needs no update
    wl_region *region = wl_compositor_create_region(compositor);
    wl_region_add(region, 0, 0, 1 << 20, 1 << 20);
    ext_background_effect_surface_v1_set_blur_region(effect_, region);
    wl_region_destroy(region);
    window_->requestUpdate();        // the region takes effect with the next commit
}

void Blur::drop() {
    ext_background_effect_surface_v1_destroy(effect_);
    effect_ = nullptr;
    window_->requestUpdate();
}

bool Blur::eventFilter(QObject *, QEvent *e) {
    if (e->type() == QEvent::PlatformSurface) {
        if (static_cast<QPlatformSurfaceEvent *>(e)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed
            && effect_)
            drop();
    } else if (e->type() == QEvent::Expose && wanted_ && !effect_) {
        QTimer::singleShot(0, this, [this] { apply(); });
    }
    return false;
}
