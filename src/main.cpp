/**
 * This is an extension of SDL3 for WebGPU, abstracting away the details of
 * OS-specific operations.
 *
 * This file is part of the "Learn WebGPU for C++" book.
 *   https://eliemichel.github.io/LearnWebGPU
 *
 * MIT License
 * Copyright (c) 2022-2024 Elie Michel
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#define SDL_MAIN_HANDLED

#include "sdl3webgpu.h"

#include <SDL3/SDL.h>
#include <webgpu/webgpu.h>

#include <atomic>
#include <cstdio>
#include <chrono>

static const char* kShaderSource = R"(
struct VertexOutput {
    @builtin(position) position : vec4<f32>,
    @location(0) color : vec3<f32>
};

struct Uniforms {
    time : f32,
};

@group(0) @binding(0) var<uniform> uniforms : Uniforms;

@vertex fn vs_main(@builtin(vertex_index) v : u32) -> VertexOutput {
    // Triangle vertices: (0, 0.6) top, (-0.6, -0.6) bottom-left, (0.6, -0.6) bottom-right
    var pos = array<vec2<f32>, 3>(
        vec2<f32>(0.0, 0.6),
        vec2<f32>(-0.6, -0.6),
        vec2<f32>(0.6, -0.6)
    );
    
    // Calculate rotation angle (full rotation every 2 seconds)
    let angle = uniforms.time * 3.14159;
    let cos_a = cos(angle);
    let sin_a = sin(angle);
    
    // Apply 2D rotation matrix
    var rotated = vec2<f32>(
        pos[v].x * cos_a - pos[v].y * sin_a,
        pos[v].x * sin_a + pos[v].y * cos_a
    );
    
    var o : VertexOutput;
    o.position = vec4<f32>(rotated, 0.0, 1.0);
    return o;
}

@fragment fn fs_main(i : VertexOutput) -> @location(0) vec4<f32> {
    // Color gradient that cycles every second
    let t = uniforms.time;
    let phase = fract(t);
    
    var color = vec3<f32>();
    if (phase < 0.25) {
        // Red to Yellow
        color = mix(vec3<f32>(1.0, 0.0, 0.0), vec3<f32>(1.0, 1.0, 0.0), phase * 4.0);
    } else if (phase < 0.5) {
        // Yellow to Green
        color = mix(vec3<f32>(1.0, 1.0, 0.0), vec3<f32>(0.0, 1.0, 0.0), (phase - 0.25) * 4.0);
    } else if (phase < 0.75) {
        // Green to Cyan
        color = mix(vec3<f32>(0.0, 1.0, 0.0), vec3<f32>(0.0, 1.0, 1.0), (phase - 0.5) * 4.0);
    } else {
        // Cyan to Red
        color = mix(vec3<f32>(0.0, 1.0, 1.0), vec3<f32>(1.0, 0.0, 0.0), (phase - 0.75) * 4.0);
    }
    
    return vec4<f32>(color, 1.0);
}
)";

struct AppState {
    WGPUInstance instance = nullptr;
    SDL_Window* window = nullptr;
    WGPUSurface surface = nullptr;
    WGPUAdapter adapter = nullptr;
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    WGPURenderPipeline pipeline = nullptr;
    WGPUBindGroupLayout bindGroupLayout = nullptr;
    WGPUBindGroup bindGroup = nullptr;
    WGPUBuffer uniformBuffer = nullptr;
    WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    std::atomic<bool> adapterReady{false};
    std::atomic<bool> deviceReady{false};
    bool running = true;
    std::chrono::steady_clock::time_point startTime;
};

static WGPUStringView makeStringView(const char* str) { return {str, WGPU_STRLEN}; }
static void printMessage(const char* prefix, WGPUStringView message) {
    std::fprintf(stderr, "%s%.*s\n", prefix, message.data ? (int)message.length : 4, message.data ? message.data : "<null>");
}

static void configureSurface(AppState& app) {
    int width = 0, height = 0;
    if (!SDL_GetWindowSizeInPixels(app.window, &width, &height) || width <= 0 || height <= 0) return;
    WGPUSurfaceCapabilities capabilities = {};
    if (wgpuSurfaceGetCapabilities(app.surface, app.adapter, &capabilities) != WGPUStatus_Success || capabilities.formatCount == 0) {
        std::fprintf(stderr, "Failed to query surface capabilities\n");
        app.running = false;
        return;
    }
    WGPUTextureFormat format = capabilities.formats[0];
    for (size_t i = 0; i < capabilities.formatCount; ++i)
        if (capabilities.formats[i] == WGPUTextureFormat_BGRA8UnormSrgb || capabilities.formats[i] == WGPUTextureFormat_RGBA8UnormSrgb) {
            format = capabilities.formats[i];
            break;
        }
    WGPUPresentMode presentMode = capabilities.presentModes[0];
    for (size_t i = 0; i < capabilities.presentModeCount; ++i)
        if (capabilities.presentModes[i] == WGPUPresentMode_Fifo) {
            presentMode = WGPUPresentMode_Fifo;
            break;
        }
    WGPUSurfaceConfiguration config = {};
    config.device = app.device;
    config.format = format;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = width;
    config.height = height;
    config.alphaMode = capabilities.alphaModes[0];
    config.presentMode = presentMode;
    wgpuSurfaceConfigure(app.surface, &config);
    app.format = format;
}

static WGPURenderPipeline createPipeline(AppState& app) {
    WGPUShaderSourceWGSL shaderSource = {};
    shaderSource.chain.sType = WGPUSType_ShaderSourceWGSL;
    shaderSource.code = makeStringView(kShaderSource);
    WGPUShaderModuleDescriptor shaderModuleDesc = {};
    shaderModuleDesc.nextInChain = &shaderSource.chain;
    WGPUShaderModule shaderModule = wgpuDeviceCreateShaderModule(app.device, &shaderModuleDesc);
    
    // Create bind group layout for uniforms
    WGPUBindGroupLayoutEntry layoutEntry = {};
    layoutEntry.binding = 0;
    layoutEntry.visibility = WGPUShaderStage_Fragment | WGPUShaderStage_Vertex;
    layoutEntry.buffer.type = WGPUBufferBindingType_Uniform;
    
    WGPUBindGroupLayoutDescriptor layoutDesc = {};
    layoutDesc.entryCount = 1;
    layoutDesc.entries = &layoutEntry;
    app.bindGroupLayout = wgpuDeviceCreateBindGroupLayout(app.device, &layoutDesc);
    
    WGPUPipelineLayoutDescriptor pipelineLayoutDesc = {};
    pipelineLayoutDesc.bindGroupLayoutCount = 1;
    pipelineLayoutDesc.bindGroupLayouts = &app.bindGroupLayout;
    WGPUPipelineLayout pipelineLayout = wgpuDeviceCreatePipelineLayout(app.device, &pipelineLayoutDesc);
    
    WGPUColorTargetState colorTarget = {};
    colorTarget.format = app.format;
    colorTarget.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragmentState = {};
    fragmentState.module = shaderModule;
    fragmentState.entryPoint = makeStringView("fs_main");
    fragmentState.targetCount = 1;
    fragmentState.targets = &colorTarget;
    WGPUVertexState vertexState = {};
    vertexState.module = shaderModule;
    vertexState.entryPoint = makeStringView("vs_main");
    WGPUPrimitiveState primitiveState = {};
    primitiveState.topology = WGPUPrimitiveTopology_TriangleList;
    primitiveState.frontFace = WGPUFrontFace_CCW;
    WGPUMultisampleState multisampleState = {};
    multisampleState.count = 1;
    multisampleState.mask = 0xFFFFFFFFu;
    WGPURenderPipelineDescriptor pipelineDesc = {};
    pipelineDesc.layout = pipelineLayout;
    pipelineDesc.vertex = vertexState;
    pipelineDesc.primitive = primitiveState;
    pipelineDesc.multisample = multisampleState;
    pipelineDesc.fragment = &fragmentState;
    WGPURenderPipeline renderPipeline = wgpuDeviceCreateRenderPipeline(app.device, &pipelineDesc);
    wgpuShaderModuleRelease(shaderModule);
    wgpuPipelineLayoutRelease(pipelineLayout);
    return renderPipeline;
}

static void renderFrame(AppState& app) {
    // Update time uniform
    auto currentTime = std::chrono::steady_clock::now();
    float elapsedSeconds = std::chrono::duration<float>(currentTime - app.startTime).count();
    wgpuQueueWriteBuffer(app.queue, app.uniformBuffer, 0, &elapsedSeconds, sizeof(elapsedSeconds));
    
    WGPUSurfaceTexture surfaceTexture = {};
    wgpuSurfaceGetCurrentTexture(app.surface, &surfaceTexture);
    if (surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_Outdated ||
        surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_Lost) {
        configureSurface(app);
        if (surfaceTexture.texture) wgpuTextureRelease(surfaceTexture.texture);
        return;
    }
    if (surfaceTexture.status == WGPUSurfaceGetCurrentTextureStatus_Timeout) {
        if (surfaceTexture.texture) wgpuTextureRelease(surfaceTexture.texture);
        return;
    }
    if (surfaceTexture.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
        surfaceTexture.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        std::fprintf(stderr, "Failed to acquire swap chain texture\n");
        app.running = false;
        if (surfaceTexture.texture) wgpuTextureRelease(surfaceTexture.texture);
        return;
    }
    WGPUTextureView textureView = wgpuTextureCreateView(surfaceTexture.texture, nullptr);
    WGPURenderPassColorAttachment colorAttachment = {};
    colorAttachment.view = textureView;
    colorAttachment.loadOp = WGPULoadOp_Clear;
    colorAttachment.storeOp = WGPUStoreOp_Store;
    colorAttachment.clearValue = {0.08f, 0.10f, 0.16f, 1.0f};
    WGPURenderPassDescriptor renderPassDesc = {};
    renderPassDesc.colorAttachmentCount = 1;
    renderPassDesc.colorAttachments = &colorAttachment;
    WGPUCommandEncoder commandEncoder = wgpuDeviceCreateCommandEncoder(app.device, nullptr);
    WGPURenderPassEncoder renderPass = wgpuCommandEncoderBeginRenderPass(commandEncoder, &renderPassDesc);
    wgpuRenderPassEncoderSetPipeline(renderPass, app.pipeline);
    wgpuRenderPassEncoderSetBindGroup(renderPass, 0, app.bindGroup, 0, nullptr);
    wgpuRenderPassEncoderDraw(renderPass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(renderPass);
    WGPUCommandBuffer commandBuffer = wgpuCommandEncoderFinish(commandEncoder, nullptr);
    wgpuQueueSubmit(app.queue, 1, &commandBuffer);
    wgpuSurfacePresent(app.surface);
    wgpuCommandBufferRelease(commandBuffer);
    wgpuRenderPassEncoderRelease(renderPass);
    wgpuCommandEncoderRelease(commandEncoder);
    wgpuTextureViewRelease(textureView);
    wgpuTextureRelease(surfaceTexture.texture);
}

static void WGPURequestAdapterCallbackImpl(
    WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* userdata, void* unused) {
    (void)unused;
    auto* app = (AppState*)userdata;
    if (status == WGPURequestAdapterStatus_Success)
        app->adapter = adapter;
    else
        printMessage("Adapter request failed: ", message);
    app->adapterReady = true;
}
static void WGPURequestDeviceCallbackImpl(
    WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* userdata, void* unused) {
    (void)unused;
    auto* app = (AppState*)userdata;
    if (status == WGPURequestDeviceStatus_Success)
        app->device = device;
    else
        printMessage("Device request failed: ", message);
    app->deviceReady = true;
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    AppState app;
    app.instance = wgpuCreateInstance(nullptr);
    if (!app.instance) {
        std::fprintf(stderr, "Failed to create WebGPU instance\n");
        return 1;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        wgpuInstanceRelease(app.instance);
        return 1;
    }
    // Create a 640x480 window
    app.window = SDL_CreateWindow("WebGPU Triangle", 640, 480, SDL_WINDOW_RESIZABLE);
    if (!app.window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        wgpuInstanceRelease(app.instance);
        return 1;
    }
    SDL_SetWindowMinimumSize(app.window, 320, 240);
    app.surface = SDL_GetWGPUSurface(app.instance, app.window);
    if (!app.surface) {
        std::fprintf(stderr, "SDL_GetWGPUSurface failed\n");
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        wgpuInstanceRelease(app.instance);
        return 1;
    }
    WGPURequestAdapterCallbackInfo adapterCallbackInfo = {};
    adapterCallbackInfo.mode = WGPUCallbackMode_AllowProcessEvents;
    adapterCallbackInfo.callback = WGPURequestAdapterCallbackImpl;
    adapterCallbackInfo.userdata1 = &app;
    wgpuInstanceRequestAdapter(app.instance, nullptr, adapterCallbackInfo);
    SDL_Event event;
    while (!app.adapterReady.load()) {
        while (SDL_PollEvent(&event))
            if (event.type == SDL_EVENT_QUIT) app.running = false;
        if (!app.running) break;
        wgpuInstanceProcessEvents(app.instance);
        SDL_Delay(1);
    }
    if (!app.running || !app.adapter) {
        if (app.adapter) wgpuAdapterRelease(app.adapter);
        wgpuSurfaceRelease(app.surface);
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        wgpuInstanceRelease(app.instance);
        return 1;
    }
    WGPURequestDeviceCallbackInfo deviceCallbackInfo = {};
    deviceCallbackInfo.mode = WGPUCallbackMode_AllowProcessEvents;
    deviceCallbackInfo.callback = WGPURequestDeviceCallbackImpl;
    deviceCallbackInfo.userdata1 = &app;
    wgpuAdapterRequestDevice(app.adapter, nullptr, deviceCallbackInfo);
    while (!app.deviceReady.load()) {
        while (SDL_PollEvent(&event))
            if (event.type == SDL_EVENT_QUIT) app.running = false;
        if (!app.running) break;
        wgpuInstanceProcessEvents(app.instance);
        SDL_Delay(1);
    }
    if (!app.running || !app.device) {
        if (app.adapter) wgpuAdapterRelease(app.adapter);
        wgpuSurfaceRelease(app.surface);
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        wgpuInstanceRelease(app.instance);
        return 1;
    }
    app.queue = wgpuDeviceGetQueue(app.device);
    configureSurface(app);
    if (!app.running) {
        wgpuQueueRelease(app.queue);
        wgpuDeviceRelease(app.device);
        wgpuAdapterRelease(app.adapter);
        wgpuSurfaceRelease(app.surface);
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        wgpuInstanceRelease(app.instance);
        return 1;
    }
    app.pipeline = createPipeline(app);
    if (!app.pipeline) {
        std::fprintf(stderr, "Failed to create render pipeline\n");
        wgpuQueueRelease(app.queue);
        wgpuDeviceRelease(app.device);
        wgpuAdapterRelease(app.adapter);
        wgpuSurfaceRelease(app.surface);
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        wgpuInstanceRelease(app.instance);
        return 1;
    }
    
    // Create uniform buffer for time
    WGPUBufferDescriptor uniformBufferDesc = {};
    uniformBufferDesc.size = sizeof(float);
    uniformBufferDesc.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    uniformBufferDesc.mappedAtCreation = false;
    app.uniformBuffer = wgpuDeviceCreateBuffer(app.device, &uniformBufferDesc);
    
    // Create bind group
    WGPUBindGroupEntry entry = {};
    entry.binding = 0;
    entry.buffer = app.uniformBuffer;
    entry.offset = 0;
    entry.size = sizeof(float);
    
    WGPUBindGroupDescriptor bindGroupDesc = {};
    bindGroupDesc.layout = app.bindGroupLayout;
    bindGroupDesc.entryCount = 1;
    bindGroupDesc.entries = &entry;
    app.bindGroup = wgpuDeviceCreateBindGroup(app.device, &bindGroupDesc);
    
    // Record start time
    app.startTime = std::chrono::steady_clock::now();

    constexpr size_t targetFPS = 120;

    while (app.running) {
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT)
                app.running = false;
            else if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
                configureSurface(app);
        }
        if (!app.running) break;
        renderFrame(app);
        // Target 120 fps: 1000ms / 120 = 8.33ms per frame
        SDL_Delay(1000 / targetFPS);
    }
    wgpuRenderPipelineRelease(app.pipeline);
    wgpuQueueRelease(app.queue);
    wgpuDeviceRelease(app.device);
    wgpuAdapterRelease(app.adapter);
    wgpuSurfaceRelease(app.surface);
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    wgpuInstanceRelease(app.instance);
    return 0;
}
