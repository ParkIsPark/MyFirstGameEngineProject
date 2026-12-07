#pragma once
#include "FGraphicsCapabilities.h"
#include <GL/glew.h>
#include <iostream>
#define GLFW_DLL
#include <GLFW/glfw3.h>

GLFWwindow* CreateCompatibilityWindow(int major,
                                      int minor,
                                      int width,
                                      int height,
                                      const char* title)
{
    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, major);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, minor);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_COMPAT_PROFILE);
    return glfwCreateWindow(width, height, title, nullptr, nullptr);
}

class FCurrentOpenGLCapabilitySource final : public IGraphicsCapabilitySource
{
public:
    bool QueryIntegerVersion(int& major, int& minor) const override
    {
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        return glGetError() == GL_NO_ERROR && major > 0;
    }

    const char* QueryVersionString() const override
    {
        return reinterpret_cast<const char*>(glGetString(GL_VERSION));
    }

    bool HasExtension(const char* extensionName) const override
    {
        return glewIsSupported(extensionName) == GL_TRUE;
    }

    bool HasRequiredComputeEntryPoints() const override
    {
        static const char* requiredEntryPoints[] = {
            "glDispatchCompute",
            "glMemoryBarrier",
            "glBindBufferBase",
            "glShaderStorageBlockBinding",
            "glBindImageTexture",
        };
        for (const char* entryPoint : requiredEntryPoints)
        {
            if (!glfwGetProcAddress(entryPoint)) return false;
        }
        return true;
    }
};

inline bool InitializeOpenGLContext(int width, int height, const char* title,
                                    GLFWwindow*& window, FGraphicsCapabilities& capabilities)
{
    // Prefer a 4.3 compatibility context for the optional Compute backend,
    // then recreate at the supported 3.3 minimum. Compatibility is temporary
    // while the deprecated fixed-function renderers remain available.
    window = CreateCompatibilityWindow(4, 3, width, height, title);
    if (!window)
        window = CreateCompatibilityWindow(3, 3, width, height, title);
    if (!window)
    {
        std::cerr << "[Engine] Unable to create an OpenGL 4.3 or 3.3 compatibility context; "
                     "this engine requires OpenGL 3.3 or newer.\n";
        return false;
    }
    glfwMakeContextCurrent(window);

    glewExperimental = GL_TRUE;
    const GLenum glewStatus = glewInit();
    glGetError(); // GLEW may leave one benign GL_INVALID_ENUM on core-capable drivers.
    if (glewStatus != GLEW_OK)
    {
        std::cerr << "[Engine] GLEW initialization failed: "
                  << reinterpret_cast<const char*>(glewGetErrorString(glewStatus)) << "\n";
        return false;
    }

    const FCurrentOpenGLCapabilitySource capabilitySource;
    capabilities = ProbeGraphicsCapabilities(capabilitySource);
    if (!capabilities.MeetsOpenGL33())
    {
        std::cerr << "[Engine] Detected OpenGL " << capabilities.major << "."
                  << capabilities.minor
                  << "; this engine requires OpenGL 3.3 or newer.\n";
        return false;
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    return true;
}
