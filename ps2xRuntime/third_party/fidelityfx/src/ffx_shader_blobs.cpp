// The port's own table of AMD's compiled shaders (instead of the SDK's blob accessors): one variant per pass.
#include "ffx_shader_blobs.h"
#include <cstring>
#include "shader_blobs.inl"

FfxErrorCode ffxGetPermutationBlobByIndex(FfxEffect effect, FfxPass pass, FfxBindStage, uint32_t, FfxShaderBlob *out)
{
    for (const auto &b : kBlobs)
        if (b.effect == effect && b.pass == pass)
        {
            memcpy(static_cast<void *>(out), &b.blob, sizeof(FfxShaderBlob));
            return FFX_OK;
        }
    return FFX_ERROR_INVALID_ENUM;
}

FfxErrorCode ffxIsWave64(FfxEffect, uint32_t, bool &wave64)
{
    wave64 = false;
    return FFX_OK;
}
