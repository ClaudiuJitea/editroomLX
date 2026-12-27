// The GPU compositor (Vulkan compute). One FrameJob is one command buffer: upload what changed, the
// composite (rendering.comp), optionally the NV12 pack (pack.comp), and one readback.
//
// Device choice (IMPLEMENTATION.md §5.4): a discrete GPU, then an integrated one. Mesa's lavapipe (a CPU
// Vulkan) only when asked (`allowSoftware`, used by the tests, or EDITROOM_VK_ALLOW_CPU=1), since the
// OpenMP path is faster on the same CPU. EDITROOM_GPU=cpu turns the GPU off; EDITROOM_VK_DEVICE=<text>
// picks the device whose name contains it.
#pragma once
#include "RenderPlan.h"
#include <QImage>
#include <QString>
#include <memory>

namespace er {

class GpuRenderer {
public:
    struct Info {
        QString device;
        QString driver;
        QString api;
        bool software = false;
        bool discrete = false;
    };

    /// Nullptr when there's no usable Vulkan device (the reason in `why`).
    static std::unique_ptr<GpuRenderer> create(bool allowSoftware = false, QString* why = nullptr);
    /// Whether a device can be had at all, cached (for tests: QSKIP when false).
    static bool available(bool allowSoftware = true);
    ~GpuRenderer();

    const Info& info() const;

    std::vector<uint8_t> render(const FrameJob& job);
    std::vector<float> renderFloat(const FrameJob& job);
    std::vector<uint8_t> renderNV12(const FrameJob& job);
    /// An HDR project's export frame as P010 (BT.2020 limited range), packed on the GPU (pack.comp): read back at
    /// 3 bytes a pixel, not the composite's 16.
    std::vector<uint16_t> renderP010(const FrameJob& job);
    /// The video scopes' points of the frame as it's exported (HLG in an HDR project), and nothing else read back
    /// (CpuRenderer::scopePoints).
    std::vector<uint8_t> scopePoints(const FrameJob& job);

    /// The VkInstance, for making a window's surface on it (QVulkanInstance::setVkInstance); none when presenting
    /// isn't possible (no surface or swapchain support).
    void* vkInstance() const;
    /// The window surface (a VkSurfaceKHR) frames are presented to, at its size in device pixels; none to stop
    /// (call that before the surface goes). False when this device can't present to it.
    bool setSurface(void* surface, int width, int height);
    /// Composes the frame and presents it in the window: nothing read back. False when it couldn't (then render).
    bool present(const FrameJob& job);
    /// Whether the viewer's swapchain is HDR now: an HDR project's frames presented as linear light with SDR white at 1
    /// and the highlights above it, for the screen's headroom (the Mac's EDR viewer).
    bool presentsHDR() const;
    /// How it's written now: ER_HDR_SCREEN (extended linear sRGB), ER_HDR_SCREEN_PQ (HDR10), or 0 (SDR).
    int hdrEncoding() const;
    /// Whether the window's desktop takes HDR frames: the surface has extended linear sRGB or HDR10 (Wayland with
    /// colour management: GNOME 48 or later, KDE Plasma 6). The desktop shows them with the screen's headroom, or
    /// maps them to SDR on a screen without HDR (SDR white stays white).
    bool screenHasHDR() const;
    /// Whether the window's screen is in HDR mode now (GNOME's or KDE's HDR switch for it): an HDR project's frames
    /// then go to an HDR swapchain where the desktop takes one. Off, they're shown as SDR, as before.
    void setHdrScreen(bool on);
    /// The surface's formats and colour spaces (VkFormat, VkColorSpaceKHR), for `--hdr-screen`.
    std::vector<std::pair<int, int>> surfaceFormats() const;
    /// The part of the frame the window shows (0…1 across and down): all of it, or what's in view of a zoomed viewer.
    void setPresentRegion(double x0, double y0, double x1, double y1);

    /// DMA-BUF frames imported so far (decoded frames that never went through memory).
    long long dmabufImports() const;
    /// Tests: the next presented image is copied back; then presentedImage() has it (as the window shows it: RGBX8888,
    /// or an HDR swapchain's values as they are, as hdrEncoding() says).
    void capturePresented();
    QImage presentedImage() const;

    /// Milliseconds the GPU spent on the last frame (timestamp queries), or -1.
    double lastGpuMs() const;

private:
    GpuRenderer();
    struct Impl;
    std::unique_ptr<Impl> d;
    std::vector<uint8_t> run(const FrameJob& job, int mode);
};

} // namespace er
