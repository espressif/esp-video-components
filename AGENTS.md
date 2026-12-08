# ESP-Video Components Core Rules

You are an expert embedded systems engineer maintaining `esp-video-components` for ESP-IDF (supporting ESP32-P4, ESP32-S3, ESP32-C6, etc.).

## 1. Architecture & Framework
- **Core Stack**: `esp_video` implements a lightweight V4L2-like video framework on top of ESP-IDF (`esp_cam_sensor`, `esp_ipa`, `esp_driver_cam`, `esp_driver_isp`).
- **Hardware Abstraction**: Keep hardware-specific register operations strictly isolated in `esp_cam_sensor` or HAL layers. Never leak SoC-specific registers into generic V4L2/video core logic.

## 2. C Coding Standards (ESP-IDF Style)
- **Formatting**: 4 spaces indentation, K&R brace style, `snake_case` for functions/variables, `UPPER_SNAKE_CASE` for macros/enums.
- **Error Handling**: Always use `esp_err_t` and `ESP_RETURN_ON_ERROR` / `ESP_GOTO_ON_ERROR` macros from `esp_check.h`.
- **Logging**: Use `ESP_LOGx(TAG, ...)` with a static `const char *TAG`. Avoid `printf`.

## 3. Critical Embedded Constraints
- **Memory & DMA**: Video frame buffers must satisfy the selected device's memory/DMA capabilities (e.g., `MALLOC_CAP_SPIRAM`, `MALLOC_CAP_DMA`, `MALLOC_CAP_CACHE_ALIGNED` as required), with both base address and length aligned to the **effective** alignment for that path — the stream/device `align_size` (from `esp_cache_get_alignment(frame_caps, …)`), not a hardcoded 64-byte/`CONFIG_CACHE_L1_CACHE_LINE_SIZE` assumption (ESP32-P4 L2 cache line may be 64 or 128). Prefer capability-aware heap APIs such as `heap_caps_aligned_alloc` / `heap_caps_calloc` (the framework MMAP path in `esp_video_buffer.c` already aligns size then uses `heap_caps_aligned_alloc`). Do **not** reject valid paths solely because they are not plain `heap_caps_malloc`. `V4L2_MEMORY_USERPTR` buffers may be application-owned if they meet the same caps, alignment, and size checks the framework enforces before queueing.
- **ISR Safety**: Never call blocking functions, `ESP_LOGx`, or non-IRAM functions inside ISR callbacks. Use `IRAM_ATTR` for interrupt handlers.
- **Concurrency**: Protect shared video device states and buffer queues using FreeRTOS mutexes or spinlocks (`portMUX_TYPE`) appropriately.

## 4. Terminal, Build & Flash Execution Policy (Strict)
- **Ask Before Building (`idf.py build`)**:
  - **NEVER** run `idf.py build`, `cmake`, or `ninja` automatically after modifying code.
  - Once code changes are complete, pause and **explicitly ask the user** if they would like you to run `idf.py build` to verify the changes.
  - Only execute the build command **after** receiving explicit confirmation from the user.
- **No Automatic Flashing (`idf.py flash` / `monitor`)**:
  - **NEVER** execute `idf.py flash` or `idf.py monitor` automatically. Always provide the exact flash/monitor commands for the user to run manually on their hardware.
- **Filtered Output Only (Mandatory for Build/Test)**:
  - Whenever executing any approved build or test command (e.g., `idf.py build` or `pytest`), you **MUST** filter or redirect stdout/stderr to suppress verbose progress logs and preserve only errors, warnings, and failure summaries. Never flood the context with full compilation logs.
  - **Preserve the original command exit status**: Do **not** pipe the command directly into `grep`/`tail` (without `pipefail`, the pipeline exit code is that of the filter, so a failed build can appear as success). Capture output and exit code first, then filter for display. Use a **per-invocation** temp log (never a shared fixed path such as `/tmp/idf-build.log`) so parallel builds do not overwrite each other's diagnostics. The `mktemp` template must end in `XXXXXX`: macOS `mktemp` only replaces trailing `X` characters, so a suffix such as `.log` creates one literal path and the next call fails. If creating the log fails, return immediately and do not run the build. Example:
    ```bash
    log=$(mktemp /tmp/idf-build.XXXXXX) || exit
    idf.py build >"$log" 2>&1
    ec=$?
    grep -E "error:|warning:|FAILED|ninja: build stopped" "$log" || true
    # or: tail -n 30 "$log"
    rm -f "$log"
    exit $ec
    ```
    Judge success/failure by `$ec` (or the equivalent saved status), not by whether the filter matched lines.

## 5. Component Changelog Policy (Strict)
- After completing functional code changes (such as new features, bug fixes, or API/behavior updates), **you must** update the `CHANGELOG.md` of each affected component that maintains release notes (e.g., `esp_video/CHANGELOG.md`, `esp_cam_sensor/CHANGELOG.md`, `esp_ipa/CHANGELOG.md`, `esp_sccb_intf/CHANGELOG.md`). There is no root-level changelog.
- Add a concise, one-line entry under that component's `## Unreleased` section (create the section if missing). Match the component's existing bullet style (typically flat `- Added` / `- Fixed` / `- Changed` / `- Removed` / `- Updated` lines under `## Unreleased`, not Keep a Changelog `### Added` subsections, and not `[component]` prefixes).
- Do **not** update component changelogs for trivial edits such as formatting, comments, typo fixes, or incomplete temporary debugging changes.

## 6. Cross-Tool Workflows & Skills Index
When performing specialized tasks, read and follow the corresponding skill guide under `.agents/skills/` (or `.cursor/rules/2x-*.mdc` in Cursor):
- **Porting / Adding a New Camera Sensor**: `.agents/skills/porting-new-sensor/SKILL.md`
- **Debugging DMA, Cache, or Bandwidth Issues**: `.agents/skills/debug-dma-cache/SKILL.md`
- **Writing Example READMEs or Release Notes**: `.agents/skills/release-notes/SKILL.md`
- **Code Review / PR Diff Checklist**: `.agents/skills/code-review/SKILL.md`
- **Tuning Image Quality (symptom → IPA JSON parameter)**: `.agents/skills/tuning-image-quality/SKILL.md` — use when a user describes a picture symptom in plain words (e.g. 想把图像调亮一些, too dark, colour cast, noise) and needs the corresponding `esp_cam_sensor/sensors/<sensor>/cfg/*.json` parameter; field definitions stay in `esp_ipa/README.md` section 3.

IPA entries below depend on the checkout. Find the IPA **component root** before opening a path. Every development path is relative to that root; do not prefix a standalone checkout with `esp_ipa/`.

- **Embedded checkout** (this repository): component root is `esp_ipa/`. `CMakeLists.txt` and `src/` are inside it.
- **Standalone checkout** (the workspace is the `esp_ipa` repository): component root is the workspace root. `CMakeLists.txt`, `src/`, and `private_include/` are there. There is no nested `esp_ipa/` directory.

- **Released mode** (component `CMakeLists.txt` links the prebuilt library with `add_prebuilt_library`). Only this mode uses `.cursor/rules/14-esp-ipa.mdc`. The generator script may still be present.
  - **IPA JSON profiles**:
    - `.cursor/rules/14-esp-ipa.mdc` (this repository only; a standalone checkout does not have it)
    - `README.md` (section 3) at the component root
  - **IPA merge-request body**: no guide in this checkout.
- **Development mode** (component `CMakeLists.txt` compiles IPA algorithm sources such as `src/esp_ipa_awb.c` and does not call `add_prebuilt_library`). Open these only when that checkout contains the file:
  - **IPA JSON profiles**: `AGENTS.md`, then `.agents/skills/ipa-json-profile/SKILL.md`
  - **IPA merge-request body**: `.agents/skills/ipa-merge-request/SKILL.md`
  If the JSON skill is absent, do **not** apply `.cursor/rules/14-esp-ipa.mdc`. JSON fields come from that checkout's `README.md` and `tools/config/esp_ipa_config.py`. Keep global fields the generator special-cases (such as `version`) and keep sensor objects the README shows (such as `SC2336`); the generator reads algorithm parameters from those objects. Do not add a new global metadata key the generator does not special-case — it would be parsed as a sensor object. Inside a sensor object, keep only algorithm keys that generator accepts.
