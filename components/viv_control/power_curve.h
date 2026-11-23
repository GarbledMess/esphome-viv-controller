#pragma once

namespace esphome {
namespace viv_control {

/// Lamp power (0..1) a leading-edge phase-angle dimmer delivers into a resistive load at a
/// given setting: P = L - sin(2 pi L) / (2 pi).
float power_at_setting(float setting);

/// The dimmer setting that delivers `power` (0..1): the inverse of power_at_setting().
/// Everything upstream works in lamp power, so the controller sees the same response at any
/// operating point (the same setting step changes power ~3x more at 50 % than at 20 %).
float setting_for_power(float power);

}  // namespace viv_control
}  // namespace esphome
