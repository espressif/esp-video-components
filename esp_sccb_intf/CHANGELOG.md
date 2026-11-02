## 1.1.0

- Added `esp_sccb_transmit_receive_reg_a8()` for burst reads with an 8-bit register address and variable-length data.

## 1.0.1

- Fixed the documented SCCB IO handle parameter name in `esp_sccb_intf.h`.
- Clarified that two-phase SCCB register reads require caller-side locking when multiple threads share a device.

## 1.0.0

- Added support for the SCCB interface via the I3C interface.

## 0.0.9

- Added information about the document system to README.md.
- Added a variable length data read/write interface for registers with an address length of 16 bits.

## 0.0.8

- Added support for transmitting / receiving `a16v32` register type

## 0.0.7

- Fix `transmit_receive_reg_a8v8()` compatibility issues caused by stop signal

## 0.0.6

- Fix `transmit_reg_a8v16()` transmission length

## 0.0.5

- Added support for transmitting / receiving 16-bit value
- Changed `transmit_reg_a16v16()`, `transmit_reg_a8v16()`, `transmit_receive_reg_a8v16()`, `transmit_receive_reg_a16v16()` default return value to `ESP_OK`

## 0.0.4

- Added timeout option in Kconfig

## 0.0.3

- Fix SCCB I2C memory leak

## 0.0.2

- Fixed IDF Dependency version. It's actually v5.3.
- Added build-only test app.

## 0.0.1

- Initial version for esp_sccb_intf component
