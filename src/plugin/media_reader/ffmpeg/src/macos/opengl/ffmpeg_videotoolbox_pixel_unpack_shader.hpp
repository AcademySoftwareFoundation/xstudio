#pragma once

#include "xstudio/ui/opengl/shader_program_base.hpp"

namespace xstudio
{
    namespace media_reader
    {

        class FFMPegVTPixelUnpackShader : public ui::opengl::OpenGLShader
        {
        public:
            FFMPegVTPixelUnpackShader(const utility::Uuid &shader_uuid);
        };
    }
}