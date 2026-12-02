---
name: release-notes
description: Workflow and templates for writing new example READMEs, updating sensor support matrices, or generating CHANGELOG entries for esp-video-components releases.
---

# Workflow: Documentation & Release Notes Generation

Invoke this guide when asked to write example documentation, update supported hardware tables, or prepare a release changelog:

## 1. Writing Example READMEs (`examples/*/README.md`)
- **Supported Targets Table**: Include a standard badge or table indicating compatible SoCs (`ESP32-P4`, `ESP32-S3`, etc.).
- **Hardware Requirements**: Explicitly list required development boards (e.g., `ESP32-P4-Function-EV-Board`), camera modules (e.g., `OV5647`, `SC2336`), and display/storage peripherals.
- **Build & Flash Commands**: Provide exact `idf.py set-target <chip>`, `idf.py menuconfig` key options, and `idf.py build flash monitor` commands.
- **Expected Output**: Include a clean snippet of expected serial monitor logs showing successful sensor probing, format negotiation, and frame streaming.

## 2. Updating Supported Sensor Tables
- When a new sensor driver is added to `esp_cam_sensor`, update the main supported sensor matrix with:
  - Sensor Model & Manufacturer
  - Interface (`MIPI-CSI` / `DVP`)
  - Supported Resolutions & Frame Rates (e.g., `1920x1080 @ 30fps`)
  - Output Pixel Format (`RAW8`, `RAW10`, `YUV422`, `JPEG`)
  - ISP Support Status (`Yes` / `No` / `N/A`)

## 3. Generating Component `CHANGELOG.md`
- Follow the **Component Changelog Policy** defined in `AGENTS.md` (update each affected component's own `CHANGELOG.md` under `## Unreleased` using flat verb-led bullets; no root-level changelog).
- Highlight any breaking API changes or Kconfig symbol renames clearly.
