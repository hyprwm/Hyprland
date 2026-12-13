#include "GLRenderbuffer.hpp"
#include "../Renderer.hpp"
#include "../OpenGL.hpp"
#include "../../Compositor.hpp"
#include "../Framebuffer.hpp"
#include "GLFramebuffer.hpp"
#include "../Renderbuffer.hpp"
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/signal/Listener.hpp>
#include <hyprutils/signal/Signal.hpp>

#include <dlfcn.h>

using namespace Render::GL;

CGLRenderbuffer::~CGLRenderbuffer() {
    if (!Core::compositor() || Core::compositor()->m_isShuttingDown || !Render::renderer() || !Render::GL::gl())
        return;

    Render::GL::gl()->makeEGLCurrent();

    if (m_framebuffer)
        m_framebuffer->release();

    if (m_rbo)
        glDeleteRenderbuffers(1, &m_rbo);

    if (m_image != EGL_NO_IMAGE_KHR)
        Render::GL::gl()->m_proc.eglDestroyImageKHR(Render::GL::gl()->m_eglDisplay, m_image);
}

CGLRenderbuffer::CGLRenderbuffer(SP<Aquamarine::IBuffer> buffer, uint32_t format) : IRenderbuffer(buffer, format) {
    Render::GL::gl()->makeEGLCurrent();
    CFramebufferBindingGuard bindings{Render::GL::gl()};
    auto                     dma = buffer->dmabuf();

    m_image = Render::GL::gl()->createEGLImage(dma);
    if (m_image == EGL_NO_IMAGE_KHR) {
        LOG(Log::ERR, "rb: createEGLImage failed");
        return;
    }

    glGenRenderbuffers(1, &m_rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, m_rbo);
    Render::GL::gl()->m_proc.glEGLImageTargetRenderbufferStorageOES(GL_RENDERBUFFER, m_image);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    m_framebuffer = makeShared<CGLFramebuffer>();
    glGenFramebuffers(1, &GLFB(m_framebuffer)->m_fb);
    GLFB(m_framebuffer)->m_fbAllocated = true;
    m_framebuffer->m_size              = buffer->size;
    m_framebuffer->m_drmFormat         = dma.format;
    m_framebuffer->bind();
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_rbo);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        LOG(Log::ERR, "rbo: glCheckFramebufferStatus failed");
        return;
    }

    m_listeners.destroyBuffer = buffer->events.destroy.listen([this] { Render::renderer()->onRenderbufferDestroy(this); });

    m_good = true;
}

void CGLRenderbuffer::bind() {
    Render::GL::gl()->makeEGLCurrent();
    m_framebuffer->bind();
}

void CGLRenderbuffer::unbind() {
    GLFB(m_framebuffer)->unbind();
}
