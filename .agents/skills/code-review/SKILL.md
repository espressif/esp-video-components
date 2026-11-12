---
name: code-review
description: Comprehensive code review checklist for esp-video-components PRs, commits, and diffs covering ESP-IDF memory safety, concurrency, V4L2 compliance, and ABI/API stability.
---

# Code Review Guidelines for `esp-video-components`

When asked to review code, a diff, or a pull request, evaluate the changes strictly as a senior ESP-IDF maintainer across the following dimensions (enforcing the core constraints in `AGENTS.md`):

## 1. Memory, DMA & Cache Safety (Critical)
- **Allocation Caps & Ownership**: Verify frame buffers and DMA descriptors use capability-aware heap APIs (`heap_caps_aligned_alloc`, `heap_caps_calloc`, `heap_caps_malloc`, etc.) with required caps (`MALLOC_CAP_DMA`, `MALLOC_CAP_SPIRAM`, `MALLOC_CAP_CACHE_ALIGNED`, …) rather than plain `malloc`/`calloc`. Accept framework MMAP allocation via aligned heap APIs and valid `V4L2_MEMORY_USERPTR` buffers when caps, alignment, size, and ownership are met.
- **Cache Line Alignment**: On SoCs with data cache over PSRAM (e.g., ESP32-P4), confirm buffer pointers and sizes match the **effective** alignment for that path — the stream/device `align_size` (set from `esp_cache_get_alignment(frame_caps, …)` in `esp_video.c`, etc.), or the value returned by `esp_cache_get_alignment()` for the same memory caps. Do **not** assume a fixed `CONFIG_CACHE_L1_CACHE_LINE_SIZE` / 64 bytes: P4 L2 cache line may be 64 or 128 depending on sdkconfig. Also verify `esp_cache_msync()` is properly invoked around DMA transfers.
- **Resource Leaks**: Check every error return path (`ESP_GOTO_ON_ERROR`) to ensure allocated memory, I2C/SCCB handles, semaphores, and ISP/CSI driver instances are cleanly freed in reverse order of creation.

## 2. Concurrency & ISR Context
- **ISR Safety**: Ensure interrupt callbacks have `IRAM_ATTR` where required and NEVER call blocking FreeRTOS APIs (use `xQueueSendFromISR` / `xSemaphoreGiveFromISR`), `ESP_LOGx`, or `malloc`.
- **Race Conditions**: Verify shared state transitions (`STREAMON`/`STREAMOFF`) and buffer queues (`qbuf`/`dqbuf`) are protected by mutexes or spinlocks (`portMUX_TYPE`) without lock-order inversion.

## 3. Hardware & Sensor Driver Quality (`esp_cam_sensor`)
- **Magic Numbers**: Flag unexplained magic register values; recommend descriptive macro definitions in `*_regs.h`.
- **Flash Placement**: Verify large register initialization tables are declared `static const` so they reside in Flash (`.rodata`) rather than precious internal DRAM.
- **Probe Cleanup**: Ensure sensor `detect()` functions leave the hardware in a clean/standby state if chip ID verification fails.

## 4. API/ABI Stability & Build Configuration
- **Backward Compatibility**: Flag breaking changes to public structs, enums, or function signatures in `include/*.h`.
- **Kconfig & CMake**: Check that new Kconfig options have proper `depends on` guards (e.g., `SOC_ISP_SUPPORTED`, `SOC_MIPI_CSI_SUPPORTED`) and `CMakeLists.txt` declares accurate `REQUIRES` vs `PRIV_REQUIRES`.
- **Documentation Sync**: Remind the author to update Doxygen comments, each affected component's `CHANGELOG.md` (per `AGENTS.md`), and keep `README.md` / `README_CN.md` synchronized if public features or configs changed.

## 5. Review Output Format
- Group findings by severity: **Critical (Must Fix)**, **Warning (Should Fix)**, and **Suggestion (Nitpick)**.
- Reference exact file names and line numbers.
- Provide concrete, copy-pasteable C code fixes for every Critical or Warning issue.
