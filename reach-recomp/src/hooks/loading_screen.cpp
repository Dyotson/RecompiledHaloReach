// reach - a campaign started from the title screen: the pre-game check and the loading screen
// that kept coming back (docs/PROJECT.md, 2026-11-27).
//
// The loading screen (the dot pattern; one object at 0x8319AC10) is "active" while byte +19117
// is set: showing, or begun and still in the delay before it shows (float +19160, counted down
// by its ticks; 3 s once a screen has been dismissed). Byte +19116 is "dismissed" and +19344
// the thread that began it (its TLS + 48); only that thread's ticks count (sub_82239638).
// sub_82239540 asks the screen "have you gone?", and the question is also the request to go:
//   - not active: 1, and nothing else happens. That is the only way to get a 1.
//   - active and still in its delay: the screen is cancelled on the spot (sub_82248EB8 ->
//     sub_822486F8 clears both bytes and reloads the delay) and "dismissed" is set again, which
//     keeps the owner's ticks from raising it (sub_822491B8: active = !dismissed while the delay
//     runs). The answer is still 0: the caller gets its 1 from the next call.
//   - showing: 0 until it has shown for 6 s, then the outro starts, and the owner's tick takes
//     the screen down at the end of it.
// The startup thread (sub_82237458) and the main thread after a map load (sub_8244AEB8) ask in a
// loop, back to back: the second question follows before anything begins the screen again.
//
// The pre-game state of the network life cycle asks once per main-thread update (its check
// sub_8227CDA8, the call at 0x8227CF2C), once a start is pending and the local peer has the map
// (status 3 or 4), and requests the game start on a 1. After START SOLO CAMPAIGN or RESUME SOLO
// CAMPAIGN on the title screen (sub_827BB908, sub_8279CB28: the only setters of byte 0x83954F38)
// the render thread drives the screen: while that start is pending (that byte) and the menu's
// fade is complete (0x8395F7D8 == 1.0), each of its frames begins the screen if it is not active
// (sub_820BB038, 0x820BB0B8), without looking at "dismissed", and the begin (sub_82248788)
// clears that byte. So when the map becomes ready during the delay (here 2.6 s after the button
// at frame_rate 60 and 4.5 s at 30, with the screen begun at 2.0 s and due to show at 4.9 s),
// every main frame's question cancels the screen and the render thread's next frame, 1.7 ms
// later, begins it again with a new delay; the next question finds a pending screen again.
// Nothing ever shows, and the game starts only when a render frame is dropped or late, so that
// two questions follow each other (about one frame in 15000): a black screen for a minute to
// more than 7 minutes in most runs, at 30 and at 60 fps. Nothing in it is mistranslated and the
// order of the two threads is the game's own. A map that is ready before the screen is begun
// does not get into this, and neither does any start from a lobby (campaign, multiplayer, co-op,
// System Link), which never sets that byte: there this hook only watches. At 30 fps the margin
// is small: a load about 0.4 s slower than here finds the screen showing. Then the game's own
// path shows the dots for 6 s and takes them down in a render pass that does not begin them
// again (the tick comes after the begin), so the next question passes and the level starts
// about 12-13 s after the button (not seen in this build yet; should the threads' order break
// there, the hook below catches the loop the same way).
//
// Here, once the pre-game check's question has, in 2 updates in a row, cancelled a screen that
// another thread began (so the screen has come back), the question is asked a second time in
// the same update, the way the other two callers ask. It finds the screen it has just cancelled
// gone, and the game starts as it does after a dropped render frame: 0 and then 1, on the
// update the game's own sequence would have passed on. The hook writes no guest memory and
// makes up no answer: both answers are the game's own. The question never cancels a screen that
// is showing, so none is cut short; a screen begun by the asking thread itself (the main
// thread's during a map load) is left to the game, and so are the other two callers' calls.
//
// REACH_LOADING_RECHECK=0 turns this off (every call goes straight to the game's code). =N asks
// again after N cancelled polls in a row instead of 2 (=300 holds the start back 5 s at 60 fps,
// which shows that this is what lets it through). A negative value only counts and logs. Log
// lines start with "loading_screen:", and a REACH_SYNCTRACE recording gets a mark for each
// cancel and each second question.

#include "../debug/sync_trace.h"
#include "../platform/guest_memory.h"

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>

using reach::GuestPtr;

REX_EXTERN(__imp__sub_82239540);  // loading screen: has it gone? (also asks it to go) -> r3 bool

namespace {

constexpr uint32_t kScreen = 0x8319AC10;          // the loading screen object
constexpr uint32_t kDismissed = kScreen + 19116;  // u8: asked to go
constexpr uint32_t kActive = kScreen + 19117;     // u8: showing, or begun and waiting to show
constexpr uint32_t kDelay = kScreen + 19160;      // f32: seconds left before it shows
constexpr uint32_t kOwner = kScreen + 19344;      // s32: index of the thread that began it, or -1
constexpr uint32_t kThreadIndex = 48;             // TLS: this thread's index (the main thread is 1)
constexpr uint32_t kVblank = 0x8319F800;          // u64 vblank counter (docs/framerate.md)
constexpr uint32_t kPreGameCheck = 0x8227CF30;    // return address of sub_8227CDA8's question

constexpr int kDefaultPolls = 2;
constexpr double kPause = 1.0;   // s without a refused poll: the next one is another start
constexpr double kStall = 20.0;  // s of refused polls before the warning (a screen that shows
                                 // stays 6 s and then plays its outro)

uint32_t LoadBE32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}

float LoadBEFloat(const uint8_t* p) {
  const uint32_t v = LoadBE32(p);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

uint64_t Vblank(const uint8_t* base) {
  uint64_t v;
  std::memcpy(&v, GuestPtr(base, kVblank), 8);
  return __builtin_bswap64(v);
}

double NowSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Cancelled polls in a row before the question is asked again; 0 = off, negative = watch only.
// The first call (the startup thread's, at boot) logs the setting.
int RecheckAfter() {
  static const int polls = [] {
    const char* v = std::getenv("REACH_LOADING_RECHECK");
    const int n = v && *v ? int(std::clamp(std::strtol(v, nullptr, 10), -1L, 1000000L))
                          : kDefaultPolls;
    if (n > 0) {
      REXLOG_INFO("loading_screen: the pre-game check asks again after {} cancelled poll(s) in a "
                  "row (REACH_LOADING_RECHECK=0 turns this off)", n);
    } else if (n < 0) {
      REXLOG_INFO("loading_screen: the pre-game check is only watched (REACH_LOADING_RECHECK={})",
                  v);
    } else {
      REXLOG_INFO("loading_screen: the pre-game check is left alone (REACH_LOADING_RECHECK={})",
                  v);
    }
    return n;
  }();
  return polls;
}

// The pre-game check runs in the network life cycle's update, on the main thread. `busy` sends
// a call straight through should a second thread ever get here meanwhile.
std::atomic_flag busy;

struct Release {
  ~Release() { busy.clear(std::memory_order_release); }
};

int refused = 0;              // refused polls since the last pass (or pause)
int row = 0;                  // how many of the latest, in a row, cancelled another thread's screen
float row_delay = 0;          // delay the first of those found left
double refused_since = 0;     // time of the first refused poll
double last_refused = 0;      // ... and of the latest
double last_gone_logged = 0;
bool stall_logged = false;
bool refused_again_logged = false;

void Forget() {
  refused = row = 0;
  stall_logged = refused_again_logged = false;
}

}  // namespace

// sub_82239540(): r3 = 1 when the loading screen is not active (the top of the file has the
// rest). Only the call from the pre-game check is looked at.
extern "C" REX_FUNC(sub_82239540) {
  const int polls = RecheckAfter();
  if (uint32_t(ctx.lr) != kPreGameCheck || polls == 0) return __imp__sub_82239540(ctx, base);
  if (busy.test_and_set(std::memory_order_acquire)) return __imp__sub_82239540(ctx, base);
  const Release release{};

  const double now = NowSeconds();
  if (refused && now - last_refused > kPause) Forget();  // an earlier start, called off
  const bool was_active = *GuestPtr(base, kActive) != 0;
  const bool was_dismissed = *GuestPtr(base, kDismissed) != 0;
  const float delay = LoadBEFloat(GuestPtr(base, kDelay));
  const int32_t owner = int32_t(LoadBE32(GuestPtr(base, kOwner)));
  const uint32_t tls = LoadBE32(GuestPtr(base, ctx.r13.u32));
  const int32_t self = int32_t(LoadBE32(GuestPtr(base, tls + kThreadIndex)));
  __imp__sub_82239540(ctx, base);
  if (ctx.r3.u32 & 0xFF) {
    if (refused) {
      REXLOG_INFO("loading_screen: the pre-game check passed by itself after {} refused poll(s) "
                  "in {:.2f} s (the last {} cancelled another thread's screen), vblank {}",
                  refused, now - refused_since, row, Vblank(base));
    }
    Forget();
    return;
  }

  if (!refused++) refused_since = now;
  last_refused = now;
  const bool active = *GuestPtr(base, kActive) != 0;
  const bool dismissed = *GuestPtr(base, kDismissed) != 0;
  // A 0 that leaves the screen not active and dismissed is the question's own cancel of a screen
  // that had not shown yet (a hard stop clears both bytes, the outro leaves the screen active).
  // If another thread began that screen, it is the one that begins it again; a screen of this
  // thread's own is the game's single-thread sequence and none of this hook's business.
  const bool cancelled = !active && dismissed;
  row = cancelled && owner != self ? row + 1 : 0;
  if (row == 1) row_delay = delay;
  if (cancelled) reach::synctrace::Mark(ctx, base, "loading_screen cancel");
  if (!stall_logged && now - refused_since > kStall) {
    stall_logged = true;
    REXLOG_WARN("loading_screen: the pre-game check has been refused for {:.0f} s ({} polls, the "
                "last {} cancelled another thread's screen); before this poll: active {}, "
                "dismissed {}, delay {:.3f} s, begun by thread {} (this is thread {}); after it: "
                "active {}, dismissed {}; vblank {}",
                now - refused_since, refused, row, int(was_active), int(was_dismissed), delay,
                owner, self, int(active), int(dismissed), Vblank(base));
  }
  const int wanted = polls > 0 ? polls : kDefaultPolls;
  if (row < wanted) return;
  if (polls < 0) {
    if (row == wanted) {
      REXLOG_INFO("loading_screen: the pre-game check cancelled the screen in {} polls in a row "
                  "(begun by thread {}, {:.2f} s of its delay left at the first) and it comes "
                  "back each time; only watching (REACH_LOADING_RECHECK={})",
                  row, owner, row_delay, polls);
    }
    return;
  }

  // Ask again in the same update. Not active: the question answers 1 and does nothing else
  // (0x82239564 -> 0x8223961C). Should the other thread have begun the screen in between, this
  // is the next poll's cancel, early, and the next poll asks again.
  ctx.lr = kPreGameCheck;
  __imp__sub_82239540(ctx, base);
  const bool gone = (ctx.r3.u32 & 0xFF) != 0;
  reach::synctrace::Mark(ctx, base, gone ? "loading_screen asked again: gone"
                                         : "loading_screen asked again: refused");
  if (gone) {
    if (now - last_gone_logged >= 1.0) {
      last_gone_logged = now;
      REXLOG_INFO("loading_screen: the pre-game check cancelled the screen in {} poll(s) in a "
                  "row ({:.0f} ms; begun by thread {}, {:.2f} s of its delay left at the first); "
                  "asked again: gone, the game starts (vblank {})",
                  row, (now - refused_since) * 1000.0, owner, row_delay, Vblank(base));
    }
    Forget();
  } else if (!refused_again_logged) {
    refused_again_logged = true;
    REXLOG_WARN("loading_screen: the pre-game check cancelled the screen in {} poll(s) in a row; "
                "asked again: refused again (now active {}, dismissed {}, vblank {})",
                row, int(*GuestPtr(base, kActive) != 0), int(*GuestPtr(base, kDismissed) != 0),
                Vblank(base));
  }
}
