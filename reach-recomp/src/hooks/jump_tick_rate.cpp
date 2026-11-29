// reach - jumping uphill at tick rates above 30 (frame_rate = 60). 2026-11-29.
//
// At 60 ticks a second a jump while walking up a slope was often lost: the biped rose for a tick
// and was pulled back onto the slope. Measured on Winter Contingency's first slope (~17 degrees,
// a scripted path): at 30 ticks every jump flies; at 60, 5 of 6 were lost. With this hook the
// jumps on that path fly at 60 with the arcs of 30, jumps up Overlook's steep (~30 degree) Yard
// ramp fly as at 30, and flat and downhill jumps are unchanged (docs/framerate.md, "Jumps lost
// uphill at 60 ticks").
//
// Why: the jump (sub_824181F8, which stores the jump tick in biped +0xA1C) switches the biped to
// biped_airborne at once. Later in the same tick, after one physics step, biped_airborne's
// next-state check (sub_8241A080, state descriptor +0x14) runs the contact update
// (sub_823DDC48, r5 = 0) and goes back to biped_ground if a Havok contact point survived the step.
// Havok keeps a contact while the gap is under the world's fixed collision tolerance (0.0328 wu).
// The gap after one step is (jump speed - uphill speed) x seconds per tick: about 0.06 at 30
// ticks, about 0.03 at 60. Back in biped_ground the ground solve adds its per-tick adhesion step
// and pulls the jump down.
//
// Here, above 30 ticks, the airborne check passes the game's own "just jumped" flag (r5 = 1,
// which skips the ground search; biped_ground's own check sends it while a tick counter of its
// state is under 0.16 s) while fewer than rate/30 ticks have passed since the jump tick (at 60:
// the checks of the jump's own tick and the next). The first ground check then comes after
// 1/30 s plus one tick of flight (0.05 s at 60), where 30 ticks check after 1/30 s. The extra
// tick keeps 30's margin: two 1/60 s steps open slightly less of a gap than one 1/30 s step
// (gravity acts between them), and on the Yard ramp, where 30 just clears the tolerance, a check
// at 1/30 s still found the ramp at 60 (logged 2026-11-29). At 30 ticks a second nothing changes.
// REACH_JUMP_AIRBORNE=0 turns it off (for comparisons).
//
// Addresses (recompiled listings): object table *(TLS+0x18) +0x44, 16-byte entries, object at
// +0xC; biped jump tick +0xA1C; biped movement mode byte +0xA52 (1 = biped mover); game time
// *(TLS+0x6C): +4 tick rate (s16), +0xC game time in ticks (it advances after the tick's
// physics step and post-update, so the check on the jump tick sees 0 ticks since the jump).

#include "../platform/guest_memory.h"

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>

using reach::GuestPtr;

REX_EXTERN(__imp__sub_8241A080);  // biped_airborne next-state check (state descriptor +0x14)
REX_EXTERN(__imp__sub_823DDC48);  // biped contact update: r4 airborne, r5 just jumped

namespace {

constexpr uint32_t kNone = 0xFFFFFFFFu;
thread_local uint32_t airborne_check = kNone;  // handle whose airborne next-state check runs

uint32_t LoadBE32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}

bool Enabled() {
  static const bool on = [] {
    const char* v = std::getenv("REACH_JUMP_AIRBORNE");
    const bool enabled = !(v && *v == '0');
    REXLOG_INFO("jump: above 30 ticks, the airborne check skips the ground search until one tick "
                "after the first 1/30 s of a jump{}",
                enabled ? "" : " (off: REACH_JUMP_AIRBORNE=0)");
    return enabled;
  }();
  return on;
}

}  // namespace

extern "C" REX_FUNC(sub_8241A080) {
  const uint32_t outer = airborne_check;
  airborne_check = ctx.r3.u32;
  __imp__sub_8241A080(ctx, base);
  airborne_check = outer;
}

extern "C" REX_FUNC(sub_823DDC48) {
  const bool mine = ctx.r3.u32 == airborne_check;
  airborne_check = kNone;  // only the check's own call (0x8241A0C4)
  if (mine && Enabled()) {
    const uint32_t tls = LoadBE32(GuestPtr(base, ctx.r13.u32));
    const uint32_t game_time = LoadBE32(GuestPtr(base, tls + 0x6C));
    const uint32_t objects = LoadBE32(GuestPtr(base, tls + 0x18));
    if (game_time && objects) {
      const uint8_t* gt = GuestPtr(base, game_time);
      const int rate = int16_t(gt[4] << 8 | gt[5]);
      const uint32_t elements = LoadBE32(GuestPtr(base, objects + 0x44));
      if (rate > 30 && elements) {
        const uint32_t biped =
            LoadBE32(GuestPtr(base, elements + (ctx.r3.u32 & 0xFFFF) * 16 + 0xC));
        if (biped && GuestPtr(base, biped + 0xA52)[0] == 1) {
          const int32_t jumped = int32_t(LoadBE32(GuestPtr(base, biped + 0xA1C)));
          const int32_t since = int32_t(LoadBE32(gt + 0xC)) - jumped;
          if (jumped != 0 && since >= 0 && since * 30 < rate) {
            static bool logged = false;
            if (!logged) {
              logged = true;
              REXLOG_INFO("jump: first gated airborne check, {} tick(s) after the jump", since);
            }
            ctx.r5.u64 = 1;
          }
        }
      }
    }
  }
  __imp__sub_823DDC48(ctx, base);
}
