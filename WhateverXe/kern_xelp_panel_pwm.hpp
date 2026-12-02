// CNP/ICP/ADP PWM facts (Linux v6.12 intel_backlight.c/intel_backlight_regs.h).
// Keep initial hardware period/polarity; VBT supplies missing initialization.
#ifndef KERN_XELP_PANEL_PWM_HPP
#define KERN_XELP_PANEL_PWM_HPP
#include <stdint.h>
namespace XELP {
struct PanelPWM {
 uint32_t period {},polarity {},minimumDuty {};
 bool valid() const {return period && period!=~0U && minimumDuty<=period;}
 static PanelPWM select(uint32_t period,uint32_t control,uint32_t strap,uint32_t hz,bool activeLow) {
  if(period==~0U || control==~0U)return {};
  if(period)return {period,control&(1U<<29)};
  if(strap==~0U || !hz || hz>65535)return {};
  const auto clock=(strap&256)?24000000U:19200000U;
  return {(clock+hz/2)/hz,activeLow?1U<<29:0};
 }
 bool duty(uint32_t brightness,uint32_t &value) const {
  if(!valid() || brightness>65535)return false;
  // Map the full brightness range to the usable duty range, including its low end.
  // Use 64-bit arithmetic for ordinary low-frequency panels.
  const auto span=period-minimumDuty;
  value=minimumDuty+uint32_t(uint64_t(span)*brightness/65535);
  return true;
 }
};
}
#endif
