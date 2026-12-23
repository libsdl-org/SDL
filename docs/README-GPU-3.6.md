We have introduced a few new functions to the GPU API in 3.6 to cover highly requested features.

**SDL_BeginGPURenderPass2 / SDL_BeginGPUComputePass2 / SDL_BeginGPUCopyPass2 / SDL_CreateGPUShader2**

There were two main oversights in SDL_BeginGPURenderPass. The first was that the depth texture layer was represented as a Uint8, so only layers up to 255 could be represented.
The second was that the API didn't support storage writes in the vertex and fragment shaders. This opens up certain advanced techniques like order-independent transparency.

SDL_CreateGPUShader2 has been introduced to support storage writes in the vertex and fragment shaders. Please note that the WebGPU backend does not support vertex writes. This is discussed further in the header documentation.

All three of the pass functions now take a corresponding pass info struct to simplify the function calls. Furthermore, these structs take SDL_PropertiesID, so in the future we could extend features without adding a new API call.

The original SDL_BeginGPURenderPass, SDL_BeginGPUComputePass, SDL_BeginGPUCopyPass and SDL_CreateGPUShader functions are not deprecated and will continue to work as they did before.
Feel free to continue using them if you don't need the new features.

So why did we introduce new compute and copy pass functions? That would be for ...

**Queries**

SDL GPU now supports two types of queries - occlusion queries in render passes, and timestamp queries in all three kinds of passes.

Occlusion queries track the number of times that the fragment shader was invoked during the query. The application can either read this information back or pass it along to a compute shader.
This should be considered a legacy feature. If you are writing a brand new renderer you probably want to use a different technique (like Hi-Z culling). However, certain legacy renderers do depend on this feature so we wanted to support it.

To use occlusion queries, create a buffer with the SDL_GPU_BUFFERUSAGE_QUERY usage flag, and assign it to `occlusion_buffer` on the render pass.
Then put the draw calls you wish to query between SDL_BeginGPUOcclusionQuery and SDL_EndGPUOcclusionQuery, using an offset where you want the result to be written.
Query results are always a Uint64, so the offset must be aligned to 8.

```c
SDL_GPUBuffer *my_occlusion_buffer = SDL_CreateGPUBuffer(
    my_device,
    &(SDL_GPUBufferCreateInfo){
        .usage = SDL_GPU_BUFFERUSAGE_QUERY,
        .size = 8
    });

SDL_GPURenderPassInfo render_pass_info = { 0 };
render_pass_info.occlusion_buffer = my_occlusion_buffer;
...
SDL_GPURenderPass *my_render_pass = SDL_BeginGPURenderPass2(my_command_buffer, &render_pass_info);

...

SDL_BeginGPUOcclusionQuery(my_render_pass, SDL_GPU_OCCLUSION_QUERY_PRECISE, 0);

// Draw calls go here

SDL_EndGPUOcclusionQuery(my_render_pass, 0);

SDL_EndGPURenderPass(my_render_pass);
```

Occlusion queries occur on the GPU timeline. You may bind the occlusion buffer in a subsequent compute pass and read from it in a compute shader. If you want to read back the result on the CPU you must use SDL_DownloadFromGPUBuffer to copy the data to a transfer buffer, acquire a fence when you submit the command buffer, poll or wait for it to be signalled, and then use SDL_MapGPUTransferBuffer to read from the transfer buffer.

Timestamp queries allow you to determine how long a pass took. To use them, assign a SDL_GPUTimestampInfo struct to your pass struct. Timestamp values will be written to offsets specified in the info struct (these must also be aligned to 8).

```c
SDL_GPUBuffer *my_timestamp_buffer = SDL_CreateGPUBuffer(
    my_device,
    &(SDL_GPUBufferCreateInfo){
        .usage = SDL_GPU_BUFFERUSAGE_QUERY,
        .size = 16
    });

SDL_GPUTimestampInfo timestamp_info = { 0 };
timestamp_info.timestamp_buffer = my_timestamp_buffer;
timestamp_info.pass_start_timestamp_offset = 0;
timestamp_info.pass_end_timestamp_offset = 8;

SDL_GPUComputePassInfo compute_pass_info = { 0 };
compute_pass_info.timestamp_info = &timestamp_info;

...

SDL_GPUComputePass *my_compute_pass = SDL_BeginGPUComputePass2(my_command_buffer, &compute_pass_info);

// Dispatch compute here

SDL_EndGPUComputePass(my_compute_pass);
```

Timestamp queries also occur on the GPU timeline. The above notes about readback also apply here.

Timestamp values are given in terms of device ticks. To convert them to wall clock time, you must use the SDL_GetGPUTimestampFrequency function, which returns a value representing nanoseconds per tick on the device, or 0 if timestamp queries aren't supported.

```c
// Call this after initializing the device
float timestamp_frequency = SDL_GetGPUTimestampFrequency(my_device);
if (timestamp_frequency == 0.0f) {
    // Timestamp queries aren't supported...
}

...

// Calculate this after reading back the timestamps
float milliseconds = (end_timestamp - start_timestamp) * timestamp_frequency / 1000000;
```

*But why can't I take timestamps at any point in the command buffer?*

That would be because tile-based graphics architectures (like phones, or any modern Apple device) do not support this. At any rate, sampling timestamps is noisy and can fail under specific circumstances. Please use them only for rough profiling information and do not use them for rendering-critical behavior.

Note that if SDL_GetGPUTimestampFrequency returns 0, it indicates that the device does not support timestamps and any timestamp queries should be expected to fail. If you use timestamp queries you are expected to handle this in your application.

*Why are my timestamps so imprecise on WebGPU?*

WebGPU intentionally limits timestamp precision to prevent timing-based fingerprinting. This helps preserve your anonymity on the Web, but it does come with the side effect of imprecise timestamp results. If you need extremely precise timestamp results, do not use the WebGPU backend.
