# ReXGlue SDK patches we carry

The ReXGlue SDK's Xenos GPU emulation is a port of Xenia from around early December 2025
(nightly 0.10.0.24, commit `bd833a2`). Upstream does not accept Xenos GPU changes
(rexglue/rexglue-sdk#456), so fixes live in `patches/rexglue-sdk/` and
`tools/build_rexglue_sdk.sh` builds a patched `librexgpu-xenos.so` from them (see
`docs/PROJECT.md` > Tooling). One patch (0025) is in the CPU code generator instead: the
script also builds a patched `rexglue` (and, for the XAM/kernel patches 0026-0027, the memory patch 0028, the wait patch 0033 and the refresh rate patch 0037, a patched `librexruntime.so`), and the reach build runs codegen with it. Most of
them are Xenia fixes the SDK never got; a few are porting slips. Every patch says "as in Xenia" in its comments and was checked against
Xenia Canary `82d0cd1f4`, the build we use as the reference.

| Patch | Area | What was wrong | Visible effect in Reach |
| --- | --- | --- | --- |
| 0001 | SPIR-V tfetch | Result exponent bias read from fetch-constant word 4 (LOD bias bits) instead of word 3 | Every texture 256x too dark: black title menu. **Fixed.** |
| 0002 | SPIR-V tfetch | Stacked-texture layer lerp started from the second layer (porting slip) | none seen |
| 0003 | SPIR-V tfetch | Missing clamp of the stacked-texture layer index (later Xenia fix) | none seen |
| 0004 | Vulkan RT cache | `k_2_10_10_10` render targets hosted as 8-bit `A8B8G8R8` (Xenia dc66d67a31 moved to `A2B10G10R10`) | lighting precision |
| 0005 | Vulkan shared memory | Resolve (compute) writes declared as `SHADER_READ` in the next barrier (Xenia a716dc6fac) | possible stale resolve data |
| 0006 | RT ownership transfer | 8888 <-> GAMMA conversion direction inverted (porting slip when gamma-as-UNORM16 was ported) | wrong colors when Reach aliases its gamma albedo target |
| 0007 | Vulkan texture cache | No barrier between two uploads into the same texture (Xenia 1fdbe569e4, c8f214e2a9) | possible mixed texels |
| 0008 | Texture cache | Texture marked up to date even if its memory was invalidated while loading (Xenia 9781a75a22) | possible stale textures |
| 0009 | Shader translator | Scalar ALU operand ignored the Z component when paired with a 3-source vector op (Xenia 92ada8ebc0) | wrong shader math |
| 0011 | Resolve clears | 64bpp clear value halves swapped (Xenia 16e1eb8e28) | 16_16_16_16 / 32_32 clears in wrong colors |
| 0013 | Draw filtering | Draws with `kill_pix_post_hi_z` but no VIZ query were rasterized (Xenia draw_util) | proxy geometry drawn into targets |
| 0015 | Vulkan RT transfer | Raw gamma bytes decoded to the lower edge of their linear range before being stored in the R16G16B16A16_UNORM gamma target; UNORM16 rounding then re-encodes some bytes one lower (Xenia decodes to the midpoint, `GammaByteToLinearMidpoint`) | red/green speckled terrain, foliage and stars in the campaign. **Fixed.** |
| 0016 | Vulkan tessellation | The adaptive tessellation vertex shader converted the edge factor's raw bits to float (`float(value)`) instead of reinterpreting them (`uintBitsToFloat`), so every edge got the maximum factor; 16-in-32 index endianness also applied an 8-in-16 swap (Xenia `tessellation_adaptive.vs`) | needed for water; the GPU hang persists (see below) |
| 0017 | SPIR-V domain shaders | Triangle domains and patch-indexed quads leave r0.w at 0; Xenia sets it to 1 | none seen yet (tessellated draws) |
| 0018 | Primitive processor | New option `skip_adaptive_triangle_tessellation` (default on): drops adaptive triangle-patch draws with a one-time warning, because the first one hangs the GPU | not a fix: those surfaces (probably water) are missing |
| 0019 | Defaults | `execute_unclipped_draw_vs_on_cpu` true, `readback_memexport` false, `gpu_allow_invalid_fetch_constants` true, as in Xenia. Without the first, a screen-space draw with clipping disabled was taken to use the whole EDRAM, so a depth buffer claimed the scene's tiles and the next ownership transfer replaced the lit scene with zeros | black 3D world in gameplay (HUD fine). **Fixed.** |
| 0020 | VIZ queries | `PA_SC_VIZ_QUERY_STATUS` bits were set ("visible") at every VIZ_QUERY end and never cleared; Xenia leaves the register alone. Also logs each query's begin/end at debug instead of info level (Reach issues dozens per frame: over 1000 log lines a second in play) | none seen; much smaller logs |
| 0021 | SPIR-V vertex position | A vertex position with W = 0 is clipped on the host; on the Xenos X/W and Y/W go to infinity and a rectangle drawn with clipping disabled covers the target. Now W = 1 and X, Y = ±2^16 (Xenia has the same gap) | Spartan missing from the Armory preview and the post-game/PROMOTED screens. **Fixed.** |
| 0022 | Vulkan occlusion queries | Host occlusion queries were switched off for good at the first query, because D3D's begin and end reports sit at different addresses and the SDK expected one; every query then returned the fake 1000 samples ("visible"). Reports are now snapshots of a running sample counter, as on the Xenos, written without waiting for the GPU: a guess (the query's last real result, zero included, as Xenia's "fast-alt") is rewritten with the real value when the GPU has finished | Reach issued its adaptive-tessellation water every frame (the draw that hangs the GPU) because the visibility test behind it always passed. **Fixed:** the draw is no longer issued in Forge or the campaign |
| 0025 | Codegen: `vmsum3fp128`/`vmsum4fp128` | The dot products ran SSE `dpps`, which gives +/-infinity (or NaN) when the sum of finite inputs overflows float32. Xenon gives QNaN `0x7FC00000`, as Xenia emulates (`DOT_PRODUCT_3/4`). Reported upstream as rexglue/rexglue-sdk#491 | none seen in Reach; in Forza Horizon the collision GJK's first termination test relied on it, and free roam crashed about half the time |
| 0026 | Kernel/XAM: `ObDereferenceObject`, `XamApp` 0x2000E, `XamTaskSchedule` | `ObDereferenceObject` on an `XEnumerator` found its object through a handle the enumerator's own fields overwrite and released an unrelated object; the content-aggregate enumeration did not write the item count on NO_MORE_FILES; `XamTaskSchedule` never released the task thread's handle. Branch `fix/xam-enumerators` in the upstream clone | Firefight froze while loading a mission. Reach's own overrides (`object_refs.cpp`, `live_xmsg.cpp`) still work around it for stock SDKs; with `REACH_SDK_OBJECT_REFS=1 REACH_SDK_XMSG=1` and this patch, Firefight loads fine (the task message block leak is not covered) |
| 0027 | Kernel/XAM: `XMPGetPlaybackController` | 10 ms sleep before answering on non-main threads (Xenia's throttle) | held the game to 45 fps; with `REACH_SDK_XMSG=1` and this patch the title screen runs 59.9 fps at `frame_rate = 60`. Branch `fix/xmp-playback-sleep` |
| 0028 | Runtime (Linux): `QueryProtect`, `Protect` | The protection of an address was looked up by reading and parsing all of `/proc/self/maps` (about 1800 lines in a Forza Horizon race). The write-watch fault handler does that on every fault while holding the global critical region, which the GPU command processor needs for its shared-memory uploads: it waited on that lock about 17% of the time. Now one `PROCMAP_QUERY` ioctl (Linux 6.11+; older kernels still parse the file) | Forza race at 60 fps: the main gain in `docs/perf.md` > GPU emulation speed |
| 0029 | Command processor | Type-0 packets wrote their registers one at a time through a virtual call, and every write ran `RegisterFile::GetRegisterInfo` (a switch over all registers) only to log unknown ones: 30% of the command processor thread in a Forza race (40 M writes a second). Type-0 runs now go through `WriteRegistersFromMem`, which copies the constant blocks in one go; known registers are a bitmap | command processor CPU per draw -30% |
| 0030 | `WAIT_REG_MEM` | A failed poll slept 1 ms; the flip waits (a value the guest's vblank interrupt handler changes) now wake right after the vblank interrupt | up to 1 ms less per frame |
| 0031 | Shared memory | `RequestRanges` allocated a vector and took the global critical region for every vertex and index buffer request, also when every page was already valid (85% of them); now that case is checked without the lock | fewer lock waits |
| 0032 | Vulkan fetch constants | Rewriting a fetch constant with the value it already has (73% of the fetch dwords a Forza race writes) invalidated the texture bindings, the vertex buffer residency and the fetch constant buffer | 45% fewer texture binding updates |
| 0033 | Threading (POSIX) | `WaitMultiple` (WaitAny/WaitAll on several handles) polled: it tried to lock every handle and slept 1 ms, over and over, so the Audio Worker (nine handles, mostly idle) used ~75% of a core; it now sleeps on one global condition variable that every signal wakes (20 ms cap as a safety net) | Audio Worker 79% -> 1% of a core (Reach menu), 80% -> 13% (Forza menu) |
| 0034 | Vulkan tessellation shaders | The GLSL the SDK generates for the tessellation vertex and hull shaders declared the system constants at set 0, binding 0. That binding is the shared memory storage buffer; the constants are at set 1, binding 0. Tessellation factors and index bounds came from guest memory at those offsets | most likely the GPU hang of the water and of `experimental/0014` (the water is not retested; see `docs/rendering.md`) |
| 0035 | Primitive processor | Tessellated triangle strips and fans were rejected ("Unsupported tessellation mode 0 for primitive type 6"). They are now drawn as triangle lists, auto-indexed and indexed (Xenia 3eab2b8b39 does auto-indexed only). `--tessellated_strips_and_fans_as_lists=false` drops them as before | black skin on Carter's and Kat's faces in cinematics (their faces are indexed discrete-tessellated strips). **Fixed** |
| 0036 | Vulkan shared memory uploads | Every upload of vertex or index data the CPU had rewritten ended the current render pass, copied between two barriers and began the render pass again (in a Forza race at 144: 52,000 render pass instances and 133,000 barriers a second). Now an upload of pages that no draw in the current render pass has read is recorded before that render pass, behind the barriers already there, and the uploads hoisted before the same render pass share one barrier pair. The draws' vertex fetch, index and memexport ranges mark the pages they read (`vulkan_hoist_shared_memory_uploads`, on) | GPU emulation time (`docs/perf.md`) |
| 0037 | Video mode (runtime) | The guest refresh rate (`video_mode_refresh_rate`, its range and `VdQueryVideoMode`'s clamp) may go up to 480 Hz instead of 240 (Forza Horizon's patch 0037, the same file) | `frame_rate = 144` needs a 288 Hz guest vblank: Reach draws a frame every 2 vblanks and ticks at half the refresh rate (`docs/framerate.md`). Without it the SDK clamps 288 to 240 Hz and the game runs 120 fps |
| 0038 | Vulkan submission | The deferred command buffer was replayed into the Vulkan command buffer and submitted on the GPU command processor thread at every submission (11% of that thread in a Forza race, mostly driver time). A "Vulkan Submission" thread does it now; fences are only waited for once their submission is in the queue, and the guest output refresh waits for its submission before handing the image to the presenter (`vulkan_threaded_submission`, on) | GPU emulation time |
| 0039 | Shared memory | `clear_memory_page_state` defaulted to on (Xenia: off, a fix for Team Ninja games): after every frame, every page the CPU had written and the GPU read was marked invalid and uploaded again, written or not (2 GB a second of copies on the command processor thread in a Forza race). Pages the CPU writes are caught by the write watches (file reads into guest memory fire them too); `--clear_memory_page_state=true` brings the old behaviour back | GPU emulation time |
| 0041 | Vulkan resolve | On the host render target path a resolve copies what the dump of the render targets wrote into the EDRAM buffer. For `k_8_8_8_8_GAMMA` targets (kept as linear UNORM16) the dump re-encoded PWL gamma, so the resolve's destination got gamma bits where the Xenos gives it linear colors (Xenia Canary 2ddc5ef: a resolve whose source is gamma always decodes). Every resolve-and-sample pass of a gamma target brightened the picture by one more PWL encode. Dumps for a resolve whose source format is gamma now write linear values (8-bit PWL data is decoded); `--vulkan_resolve_gamma_to_linear=false` brings the old behaviour back | a white haze for about 0.2 s whenever the pause menu opens or closes (the captured frame goes through three such passes). **Fixed.** |

The former `experimental/0014` (tessellated triangle strips/fans as lists) is now 0035. It hung the
GPU, most likely because of the binding fixed by 0034: with 0034 the same draws run fine.

Audit method (worth repeating for the rest of the GPU code): normalize SDK and Xenia
sources (strip comments/whitespace, `xe::`/`rex::`), diff statement by statement, and look
for near-identical statements with one token changed; then list Xenia commits after the
fork point that touch the same files and check which the SDK has. RenderDoc scripts for
confirming a suspect on a live capture are in `tools/renderdoc/`.

## The red terrain (fixed by 0015)

Reach draws its alpha-tested and forward-lit surfaces (foliage, terrain detail, stars) into
the light buffer as `k_2_10_10_10_FLOAT` (7e3, three exponent and seven mantissa bits per
channel), re-aliases those EDRAM tiles as `k_8_8_8_8_GAMMA` and then as `k_8_8_8_8`, and
resolves them to 0x02354000. A full-screen "combine" pass reads that memory as
`k_2_10_10_10_AS_16_16_16_16` with an exponent bias of +3 and decodes the 7e3 bits by hand
(`floor`/`fract`/`exp2`). The bits only survive if every host-side conversion along the way is
exact. Our gamma render targets are stored as linear R16G16B16A16_UNORM: the transfer decoded
each gamma byte to the exact lower edge of its linear range (e.g. 72/1023), UNORM16 storage
rounded some of those just below the edge, and the truncating re-encode in the EDRAM dump
returned the byte minus one. Because the 10-bit fields straddle bytes, one LSB in byte 1 moved
the top bits of red from 68 to 835, which the combine decodes as 2^6: bright red. Xenia
decodes to the midpoint of the range, which survives the round trip; 0015 ports that.

Found by capturing the same cinematic shot in Xenia (profile copied into its content folder,
virtual pad, `trigger_capture.py`) and in our build (`REACH_RDCAPTURE_TRIGGER`), then
`resolves.py` (identical resolve sequences), `pick.py` on the combine draw's inputs at matching
foliage pixels (Xenia: small 7e3 values; ours: R field 835), `phist.py` to follow one pixel's
bytes back to the ownership transfer, and recomputing the expected bytes by hand.

Wrong turns worth knowing about: the combine pass writes garbage-red for every pixel that
does not hold 7e3 data in Xenia too; later material draws (blending off) overwrite it, so a
red combine output alone is not a bug. Xenia 82d0cd1 converts only auto-indexed tessellated
triangle strips/fans to lists; indexed ones still hit `default: return false` there, so the
dropped indexed strips are not a difference between the two.

## The black gameplay world (fixed by 0019)

In gameplay the 3D world was black while the HUD drew. A capture of such a frame showed the
tone-map pass reading an all-zero scene; bisecting the HDR scene target found an ownership
transfer (EID 11431) that copied a freshly created R10G10B10A2 target over it. Before that,
the resolve of tile 675 dumped its EDRAM from a *depth* buffer at base 1350: the SDK believed
the depth buffer owned the scene's tiles because a draw with clipping disabled was assumed to
cover all of EDRAM. Xenia estimates such draws' extent by running the vertex shader on the CPU
(`execute_unclipped_draw_vs_on_cpu`, default true; the SDK had it false). Its help text
describes exactly this corruption. Setting it also removed the cyan/teal cast on foliage.

## The missing Armory Spartan (fixed by 0021)

The Armory preview panel and the post-game screens (CREDITS EARNED, PROMOTED) were empty. The
Spartan itself renders fine: an off-screen 640x576 pass draws it into a G-buffer, lights it
into an 8888 target, resolves that to 0x0240E000, and the UI composites the texture with
premultiplied alpha (`src + dst * (1 - src.a)`), so its alpha channel is the model's coverage.
The material draws leave alpha at 0 on the model. Two full-screen rectangles end the pass: the
first writes alpha = 1 everywhere (alpha-only write mask, no depth test); the second, depth
tested, clears colour and alpha to 0 on the background. The first never rasterized, so the
model went out with alpha 0 and the composite drew nothing.

Its vertex shader (`shader_18355F1696162C19` with `--dump_shaders`) is one of Bungie's
screen-space rectangle shaders, but fetches the position as `xy0_` where the others use `xy1_`,
and exports `oPos = r1.xyzz`: W is 0. `PA_CL_VTE_CNTL` says W is not reciprocal and X/Y are not
divided, so the Xenos divides X and Y by 0 and, with clipping disabled, the rectangle covers the
whole target. A host GPU clips every primitive with W = 0. 0021 makes the vertex epilogue emit
W = 1 and X, Y = sign * 2^16 for such vertices (the first try, a tiny positive W, covered only
half the panel: the clipper's `1 + w` rounded to 1). Xenia 82d0cd1 has the same empty panel and
the same clipped draw.

Found with a RenderDoc capture of the helmet screen: `savetex.py` on the composite draw showed
the texture's RGB holding the lit Spartan and alpha 0 everywhere; saving the off-screen target
at each draw of the lighting pass found the draw that should set alpha, the pixel history listed
no fragments for it, and `postvs.py` showed W = 0.

Open GPU issues in the campaign (Winter Contingency):

- Faint cyan speckles on the near ground in the Falcon landing shot were seen before 0019;
  recheck (0019 removed the teal cast in gameplay).
- ~~About 4 indexed, discrete-tessellated triangle strip draws per frame are dropped~~: the
  faces of Carter and Kat in cinematics; drawn since 0034 + 0035 (`docs/rendering.md`).
- GPU hang (amdgpu `ring gfx timeout`, `VK_ERROR_DEVICE_LOST`) about 4 minutes into the
  campaign as the Falcons take off, and on Sword Base in Forge: the first adaptive-tessellation
  draw (`kTrianglePatch`, float32 edge factors, `VGT_HOS_MAX_TESS_LEVEL` 15; the water) hangs
  RADV. 0016 fixed the factor decoding and 0017 the domain-shader setup, but the hang stays
  (likely cause found later: the tessellation shaders read their factor range from the wrong
  descriptor set, fixed by 0034; the water itself is not retested);
  0018 skips these draws. **Why the game issues them at all (fixed by 0022):** in Xenia the
  game issues the water pair (a 996-point memexport that computes the edge factors, VS
  `E43930922B695042`, then the patch draw, VS `9ABC75772F0D46B1`) only in the first frames of
  Sword Base and never at the Falcon shots; in our build it issued them every frame. The
  difference was occlusion queries: the SDK disabled host queries at the first EVENT_WRITE_ZPD
  pair (begin and end reports at different addresses), so every query answered "1000
  samples". With real results (0022) the game stops issuing the water once its visibility
  query reports zero: no water draw in 6 minutes of Forge on Sword Base or through the campaign's Falcon takeoff and
  first gameplay, at 30 fps. A
  blocking first version (waiting for each query) cost a third of the frame rate (18.5 fps in
  Forge); guessing "visible" while waiting (Xenia's default "fast") let the water through
  every other frame, because Reach reads a result before the GPU has produced it. The hang
  itself is unsolved, so 0018 stays on for the frames where the game does issue the draw.
- The SDK's D3D12 backend needs the same midpoint decode (Xenia has it in
  `d3d12_render_target_cache.cc`) before Windows builds, and its DXBC translator the W = 0
  handling of 0021.

## White flash when the pause menu opens and closes (fixed by 0041)

When the pause menu opened or closed, in the campaign and in Firefight, the picture faded
through a bright white haze for about 0.2 s instead of fading straight to the menu or back to
the game. Builds from before the project's recent patches flash the same, and it does not depend
on resolve or memexport readback (none, fast, full).

What the game does: it shows a captured copy of the finished frame, HUD included, cross-faded
with the menu. Guest frame dumps of the closing fade (`REACH_FRAMEDUMP_BURST`, readback on)
show the paused frame washed out for 4 frames; fitting them against the paused frame, each is
the paused frame after exactly three more Xenos PWL gamma encodes (mean absolute error 2 of
255, against 28 for two encodes and 14 for four). So the copy went through three gamma
resolve-and-sample passes, and each one encoded the colors once more.

The cause: on the host render target path the SDK dumps the render targets covering a resolve
into the EDRAM buffer and the resolve copies from there. A `k_8_8_8_8_GAMMA` target is kept as
linear R16G16B16A16_UNORM, and its dump re-encoded PWL gamma to recreate the EDRAM bits; the
resolve then copied those bits (bitwise for a `k_8_8_8_8` destination). On the Xenos, a resolve
whose source is gamma gives its destination linear values: Xenia Canary changed its resolves to
that in 2ddc5ef ("gamma sources seen by resolve are always being decoded, keyed only on the
source format"). 0041 does it in the dump: for a resolve whose source format
(`RB_COLOR_INFO` of `copy_src_select`) is gamma, a dump-pipeline key bit makes the dump write
gamma targets' linear values as they are and decode PWL bits (8-bit gamma storage,
`gamma_render_target_as_unorm16 = false`, or `k_8_8_8_8` data resolved as gamma) to linear.
Every resolve shader then sees linear values, so the decode comes before MSAA averaging and the
exponent bias, as in Canary. Other resolves and the dumps for them are unchanged.

Results (Linux, RTX 5070): pause menu in the campaign, guest frame dumps: opening 91 -> 76 ->
63 -> 53 -> 46 -> 44 and closing 44 -> 55 -> 85 -> 95 -> 96 (mean brightness, no wash; before:
179 139 106 81 63 58 and 196 224 226 227). Recorded from the screen as played (no readback): no
bright frames, where the same run with `--vulkan_resolve_gamma_to_linear=false` has all four
flashes back. A normal gameplay frame at the same moment has the same mean brightness with and
without 0041 (38.8 / 38.9), and the campaign intro's bursts match apart from the cinematic's own
white fades caught at different moments. The menu's background is darker than before (44
against 58): it is a blurred copy of the frame through the same passes.

A read-only review (three reviewers and a check of each finding against the code, the patch
and Canary's history) found it matches Canary on the host render target path and no blocker.
Known differences, all minor:
- Not covered: the fragment shader interlock path (`--render_target_path_vulkan=fsi`, which
  the SDK also falls back to by itself without R16G16B16A16_UNORM render targets), whose
  resolves read the EDRAM buffer directly and still copy gamma bits, and the D3D12 backend.
  Canary decodes in the resolve shaders, which the SDK ships as prebuilt SPIR-V. So FSI-vs-host
  comparisons now differ on gamma-source resolves.
- Precision: the linear values pass through the 8-bit EDRAM layout, so a gamma-source resolve
  into a wider format gets 8-bit linear steps (Canary decodes to 10-bit codes). Gamma targets
  kept as UNORM16 are dumped as round(255 x linear), skipping the PWL quantization the EDRAM
  would apply: -2 to +1 of 255 from Canary for about 41% of values.
- Tiles under a gamma-source resolve owned by host render targets of other 32bpp formats are
  still copied raw (Canary would decode whatever bits the EDRAM holds).
The other half of 2ddc5ef (texture fetch scaling of unsigned-biased components) is not part of
0041.

## Dot products: overflow is QNaN (0025)

Xenia's x64 backend (`DOT_PRODUCT_3`/`DOT_PRODUCT_4` in `x64_sequences.cc`, Canary
`82d0cd1`) multiplies and adds in float64, in the order (x + z) + y, or (x + z) + (y + w),
and rounds the sum to float32. If that float32 has an all-ones exponent while the float64 sum
is finite (finite inputs whose dot product overflows), the result is QNaN `0x7FC00000` in all
four lanes. An infinity or NaN that came from the inputs passes through.

The codegen keeps `dpps` and adds one branch on the exponent of its result (an `extractps`,
an `add` and a fused compare-and-jump, never taken in practice). Only a non-finite result
takes the cold path, which redoes the sum as Xenia does, so every non-finite case matches
Xenia: overflow gives QNaN, products that overflow float32 but cancel give Xenia's finite
float64 sum, and inputs with infinities or NaNs keep them. What remains different: a finite
`dpps` result can differ from the float64 sum in the last bit (Xenia keeps float64 because
it matches the console more often), and a sum within half an ulp of FLT_MAX could round to
FLT_MAX in float32 where float64 overflows. Accumulating every dot product in float64
cost 11% (vmsum3fp128) and 54% (vmsum4fp128) more latency than `dpps` plus the check in a
dependent chain on the Ryzen 7 7800X3D, at the same throughput, and would change the last
bit of ordinary results everywhere; it was left out. In the games the patch costs nothing
measurable: the same frame times and CPU use before and after (`docs/perf.md`).

The patch also adds cases to the SDK's PPC tests (`tests/ppc/asm/instr_vmsum3fp128.s`,
`instr_vmsum4fp128.s`): an overflow, an infinite input, and products that overflow but
cancel.

## Runtime fixes outside the patches

`librexruntime.so` is not rebuilt, so kernel and XAM fixes are `__imp__` overrides in
`reach-recomp/src/kernel/` (they forward to the SDK through `dlsym(RTLD_NEXT)` where they
only adjust it):

- **Critical sections** (`critical_section.cpp`): a solo Firefight game froze after four
  minutes. The main thread waited forever in `RtlEnterCriticalSection` on one of the
  game's named locks (table 0x8394DFD0, entry 14), which nobody held: lock count 0, no
  owner. The SDK, like Xenia, hands the lock over through the auto-reset event in the
  critical section's dispatcher header. The runtime binds that event to a host object by a
  handle it writes into the header itself (`wait_list_blink`). Here the same handle
  (0xF8000250) was also in a heap object at 0x30655018, so two guest objects shared one host
  event and the release's signal never reached the waiter. Contended waiters now block on a
  host semaphore keyed by the critical section's address; the guest-visible fields keep their
  meaning. Firefight then ran 10+ minutes several times without freezing.
  `REACH_SDK_CRITICAL_SECTIONS=1` restores the SDK's version.
- **Presentation** (`src/main.cpp`, `src/platform/vulkan_hooks.cpp`): the game sets the
  SDK's `vulkan_allow_present_mode_*` defaults to FIFO only (the SDK's IMMEDIATE tears) and
  wraps calls in the Vulkan device's function table to log swapchain present modes and time
  presents. On Linux the SDK repainted the window nonstop because its achievement
  notification dialog is always registered with the ImGui drawer;
  `src/platform/achievement_toast.cpp` registers it only while a toast shows. Not fixed: the
  presenter rebuilds its output pipeline on every paint (it never stores `swapchain_format`;
  Xenia has the same gap), now once per guest frame. [`docs/perf.md`](perf.md) has the
  details.
- `XamEnumerate` completion codes (`xam_enumerate.cpp`), headless `XamShowKeyboardUI`
  (`xam_keyboard.cpp`), files marked delete-on-close (`file_delete_on_close.cpp`), file size
  after writes (`file_size_refresh.cpp`), Winsock TCP (`live_tcp.cpp`) and the Xbox LIVE
  messages (`live_xmsg.cpp`): see the comments at the top of each file.
