// AMD FSR 2 and FSR 3 upscaling and FSR 3 frame generation for the game's picture as paraLLEl-GS draws it.
// They need what the PS2 never had to say: the depth of each pixel, where it was a frame ago, and a picture that is shifted by
// a part of a pixel each frame. Depth comes from the GS's own depth buffer, motion from the game's camera and, for what moves
// by itself, from comparing the two pictures. Everything here runs on the GS thread.
#pragma once
#include "gs_interface.hpp"
#include "device.hpp"
#include <memory>

namespace GsTemporal
{
    enum class Upscaler
    {
        None,
        Fsr2,
        Fsr3,
        Fsr4 // Windows, Radeon RX 6000 and newer; elsewhere FSR 3 steps in
    };
    struct Options
    {
        Upscaler upscaler = Upscaler::None;
        int scale = 2;           // of 512x448
        bool generate = false;   // also a picture between the last one and this one
        float sharpness = 0.0f;  // 0 = off
    };
    struct Result
    {
        Vulkan::ImageHandle picture; // empty: show the GS's own
        Vulkan::ImageHandle between; // goes before it; empty when there is none
    };

    class Engine final : public ParallelGS::GameFrameListener
    {
    public:
        Engine(Vulkan::Device &device, ParallelGS::GSInterface &gs);
        ~Engine() override;
        void SetOptions(const Options &options); // before the frame begins; cheap when nothing changes
        void Camera(const float *worldToScreen); // of the frame the game begins to build
        // The picture just scanned out (layout TRANSFER_SRC), after its flush.
        Result Process(const Vulkan::Image &scanout);
        bool Fsr4Works() const; // false once it was tried in vain
        void Reset(); // the next picture has nothing to do with the last
        // Tests: average colour error (1/255) of the last frame moved by the camera, by nothing, by the motion found.
        void Debug(const char *folder, unsigned index);

        muglm::ivec2 frame_begins() override;
        void world_finished(const ParallelGS::GameFrameInfo &info) override;
        bool wants_finished_frame() override;
        void frame_finished(const ParallelGS::GameFrameInfo &info) override;
        void frame_copied() override;
        void world_triangle(const ParallelGS::VertexPosition *pos, const ParallelGS::VertexAttribute *attr, uint64_t tex0, bool perspective) override;

    private:
        struct Impl;
        std::unique_ptr<Impl> m;
    };
}
