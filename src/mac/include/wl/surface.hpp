#pragma once
// A Cocoa view backed by a CAMetalLayer, shared by the window and the layer panels (see src/wl/surface.hpp).
#include <cstdint>

#include "wl/input.hpp"
#include "wl/protocols.hpp"

struct lymac_view;
struct lymac_callbacks;

namespace lyren::wl {

    class Display;

    class Surface : public SurfaceSink {
    public:
        explicit Surface(Display &display)
        : display_(display) {}
        ~Surface() override;

        Surface(const Surface &) = delete;
        Surface &operator=(const Surface &) = delete;

        // The CAMetalLayer, for the renderer.
        wl_surface *surface() const;
        double scale() const {
            return scale_;
        }
        bool frame_pending() const {
            return frame_pending_;
        }

        // Backend plumbing.
        lymac_view *view() const {
            return view_;
        }
        virtual void geometry(int w, int h, double scale, bool fullscreen, bool maximized) = 0;
        void frame_done();
        virtual void close_requested() {}

    protected:
        friend struct SurfaceCallbacks;
        // What the Cocoa view reports to this surface.
        lymac_callbacks callbacks();
        uint32_t buffer_px(int logical) const {
            return static_cast<uint32_t>(logical * scale_ + 0.5);
        }
        void request_frame();
        void attach(lymac_view *view);

        virtual void on_frame_done() = 0;

        Display &display_;
        lymac_view *view_ = nullptr;
        double scale_ = 1;

    private:
        bool frame_pending_ = false;
    };

} // namespace lyren::wl
