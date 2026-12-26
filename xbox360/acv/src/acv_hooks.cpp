// Armored Core V (Xbox 360) hooks and overrides.

#include "generated/default/acv_funcs.h"

#include <rex/ppc/midasm.h>

// The movie stop thread waits forever for a PulseEvent, and a pulse sent while it is busy is lost:
// the game then hangs when a movie opens or is skipped. Wait 16 ms at a time instead, the thread
// rechecks its request flags after every wait.
REX_MIDASM_HOOK(MovieStopWait, (PPCRegister& timeout_us)) {
  timeout_us.s64 = 16000;
}
REX_MIDASM_AT(MovieStopWait, 0x8243B6D0, after, r4);
