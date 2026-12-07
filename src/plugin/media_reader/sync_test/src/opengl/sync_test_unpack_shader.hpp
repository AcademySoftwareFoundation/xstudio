#pragma once

#include "xstudio/ui/opengl/shader_program_base.hpp"

namespace xstudio
{
    namespace media_reader
    {
        class AudioSyncTestPixelUnpackShader : public ui::opengl::OpenGLShader
        {
        public:
            AudioSyncTestPixelUnpackShader(const utility::Uuid &shader_uuid);
        };
    }
}