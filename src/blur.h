// Background blur through the Wayland ext-background-effect-v1 protocol.
#pragma once
#include <QObject>
#include <QString>

class QWindow;
struct wl_compositor;
struct wl_display;
struct wl_event_queue;
struct ext_background_effect_manager_v1;
struct ext_background_effect_surface_v1;

class Blur : public QObject {
public:
    explicit Blur(QWindow *window);
    ~Blur() override;
    bool supported();
    QString status();                 // text for the Settings page
    void setEnabled(bool on);

    // used by the protocol listeners
    wl_compositor *compositor = nullptr;
    ext_background_effect_manager_v1 *manager = nullptr;
    uint32_t capabilities = 0;

protected:
    bool eventFilter(QObject *, QEvent *) override;

private:
    void apply();
    void drop();
    QWindow *window_;
    wl_display *display_ = nullptr;
    wl_event_queue *queue_ = nullptr;
    ext_background_effect_surface_v1 *effect_ = nullptr;
    bool wanted_ = false;
};
