#pragma once

// Force-included into the SNES SPC core so the Super Metroid music converter can see every DSP register write.
extern void (*gSpcDspWriteHook)(int time, int addr, int data);

#define SPC_DSP_WRITE_HOOK(time, addr, data) \
    ((gSpcDspWriteHook != nullptr) ? gSpcDspWriteHook((time), (addr), (data)) : (void)0)
