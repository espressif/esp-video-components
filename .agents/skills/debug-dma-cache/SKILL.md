---
name: debug-dma-cache
description: Troubleshooting guide for frame tearing, Cache coherency issues, DMA alignment, PSRAM bandwidth bottlenecks, or ISP pipeline stalls on ESP32-P4/S3.
---

# Debugging DMA, Cache, and Bandwidth Issues

Invoke these practices when debugging corrupted frames, green lines, or DMA timeouts:

1. **Cache Synchronization**: On SoCs with data cache over PSRAM (like ESP32-P4), ensure `esp_cache_msync()` is called with `ESP_CACHE_MSYNC_FLAG_DIR_M2C` (Memory-to-Cache) after DMA writes a frame before CPU reads it, and `C2M` before DMA reads CPU-modified buffers.
2. **Buffer Alignment**: Verify that buffer base addresses AND buffer sizes match the path's effective alignment — the stream/device `align_size` (from `esp_cache_get_alignment(frame_caps, …)` / `SET_STREAM_BUF_INFO`), or query `esp_cache_get_alignment()` for the same caps. Do **not** hard-check only `CONFIG_CACHE_L1_CACHE_LINE_SIZE` / 64 bytes; on ESP32-P4 the L2 cache line can be 64 or 128 depending on sdkconfig, and a 64-only check can miss misaligned buffers.
3. **PSRAM Bandwidth**: High-resolution/high-FPS streams (e.g., 1080p@30fps) can saturate PSRAM bandwidth when ISP, PPA, and H.264 run concurrently. Check `CONFIG_SPIRAM_SPEED` (200MHz recommended on P4) and DMA burst size settings.
4. **CSI/ISP Underrun**: Check if `VIDIOC_QBUF` is being called fast enough by the application task. There is no global `CONFIG_ESP_VIDEO_BUFFER_COUNT` — locate the app's `VIDIOC_REQBUFS` call and raise the `req.count` source (e.g., `BUFFER_COUNT` in `capture_stream`, `CONFIG_EXAMPLE_CAMERA_VIDEO_BUFFER_NUMBER` / `EXAMPLE_CAMERA_VIDEO_BUFFER_NUMBER` in `simple_video_server`, or that example's own constant/Kconfig). Changing an unrelated sdkconfig symbol will not allocate more buffers.
