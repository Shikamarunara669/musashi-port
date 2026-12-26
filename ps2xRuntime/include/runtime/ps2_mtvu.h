// VIF1/VU1/GIF worker thread (PS2X_MTVU=1): VIF1 and GIF DMA data are copied at kick time and run on a
// worker, in order, while the EE goes on. Anything on the EE side that reads or changes what that work
// touches (VU1 memory, VIF1/GIF/GS registers, direct GS access) calls ps2MtvuSync() first.
#pragma once

// Waits until the worker has run everything queued. No-op when the worker is off or on the worker itself.
void ps2MtvuSync();
// True when the worker is on.
bool ps2MtvuEnabled();
