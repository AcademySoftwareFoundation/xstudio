#pragma once

#include "xstudio/ui/metal/shader_program_base.hpp"

namespace xstudio
{
    namespace media_reader
    {

        class FFMPegVTPixelUnpackShader : public ui::metal::MetalShader
        {
        public:
            FFMPegVTPixelUnpackShader(const utility::Uuid &shader_uuid) {}
            virtual ~FFMPegVTPixelUnpackShader() = default;
        };
    }
}