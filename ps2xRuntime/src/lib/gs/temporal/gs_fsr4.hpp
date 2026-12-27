// AMD FSR 4 from AMD's own signed library (amd_fidelityfx_upscaler_vk.dll beside the program; Windows). It runs on Radeon RX
// 6000 and newer. Without the library or such a card Open() says no, and FSR 3 does the work.
#pragma once
#include "volk.h"
#include <cstdint>

namespace GsTemporal
{
    class Fsr4
    {
    public:
        struct Frame
        {
            VkCommandBuffer cmd;
            VkImage color, depth, motion, reactive, output; // all in layout GENERAL; RGBA8, R32F, RG16F, RG8, RGBA8
            float jitterX, jitterY, fov, near_, far_, metres, delta, sharpness;
            bool reset;
        };
        ~Fsr4() { Close(); }
        bool Open(VkDevice device, VkPhysicalDevice physical, uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH);
        bool Dispatch(const Frame &frame);
        void Close(); // the graphics chip must be done with it
        const char *Version() const { return m_version; }

    private:
        void *m_context = nullptr;
        uint32_t m_rw = 0, m_rh = 0, m_w = 0, m_h = 0;
        char m_version[64] = {};
    };
}
