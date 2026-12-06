#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <initializer_list>
#include "menu_state.h"
#include <optional>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/displaylist.h>
#include <gx2r/surface.h>
#include <gx2r/buffer.h>
#include <gx2r/draw.h>
#include <coreinit/cache.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/time.h>
#include <coreinit/title.h>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <gfd.h>
#include <gx2/context.h>
#include <gx2/draw.h>
#include <gx2/registers.h>
#include <gx2/shaders.h>
#include <gx2/texture.h>
#include <gx2/sampler.h>
#include <gx2/utils.h>
#include <gx2/state.h>
#include <coreinit/core.h>
#include <coreinit/thread.h>
#include "filter_gsh.h"
#include "gamma_gsh.h"
#include "levels_gsh.h"
#include "levels_linear_gsh.h"
#include "filter_fused_gsh.h"
#include "gamma_fused_gsh.h"
#include "levels_fused_gsh.h"
#include "levels_linear_fused_gsh.h"
#include "levels_fast_gsh.h"
#include "levels_linear_fast_gsh.h"
#include "levels_linear_bright_gsh.h"
#include "levels_square_fast_gsh.h"
#include "gamma_square_fast_gsh.h"
#include <coreinit/dynload.h>
#include <gx2/swap.h>
#include <gx2/surface.h>
#include <wups.h>
#include <wups/storage.h>
#include <wups/config_api.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemIntegerRange.h>
#include <wups/config/WUPSConfigItemStub.h>

extern "C" void GX2GetCurrentScanBuffer(GX2ScanTarget target, GX2ColorBuffer *buffer);
static_assert(sizeof(GX2ColorBuffer) == 0x9c);

WUPS_PLUGIN_NAME("Screen Filter");
WUPS_PLUGIN_DESCRIPTION("Independent TV and GamePad color filters with persistent settings");
WUPS_PLUGIN_VERSION("v1.0.0");
WUPS_PLUGIN_AUTHOR("WildGian");
WUPS_PLUGIN_LICENSE("GPL-3.0");
WUPS_USE_STORAGE("screenfilters");

// Immutable, validated performance policy; no runtime atomic loads.
// Removed legacy instrumentation: no storage writes, no atomics, no sampling.
// Retained source-level no-op names keep the previously verified branch structure readable.
struct DiscardedCounter { constexpr explicit DiscardedCounter(uint32_t=0) {} constexpr uint32_t load(std::memory_order=std::memory_order_seq_cst) const { return 0; } constexpr void store(uint32_t,std::memory_order=std::memory_order_seq_cst) const {} constexpr uint32_t fetch_add(uint32_t,std::memory_order=std::memory_order_seq_cst) const { return 0; } };
struct FixedFlag { bool value; constexpr bool load(std::memory_order = std::memory_order_seq_cst) const { return value; } };
static screenfilter::Settings settings;
static std::atomic<bool> diagnosticsEnabled{false};

struct GammaChannel {
    const char *getName;
    const char *setName;
    const int32_t minimum, maximum;
    std::atomic<bool> enabled{false}, retryRestore{false};
    std::atomic<int32_t> percent{100}, pending{0};
    std::atomic<uint32_t> writes{0};
    std::atomic<int32_t> status{-1}, baseMilli{0}, readMilli{0};
    bool needsRestore = false;
    float baseline = 0.0f;
    int32_t lastRequested = 100;
};
static GammaChannel tv{"GX2GetTVGamma", "GX2SetTVGamma", 80, 130};
static std::atomic_flag busy = ATOMIC_FLAG_INIT;
using GetGamma = void (*)(float *);
using SetGamma = int (*)(float);

// Do not use the write limits to validate the quantized readback.
static bool validTarget(float v) { return std::isfinite(v) && v >= 0.8f && v <= 1.3f; }
static bool validRead(float v) { return std::isfinite(v) && v >= 0.5f && v <= 2.5f; }
static int32_t milli(float v) { return validRead(v) ? static_cast<int32_t>(v * 1000.0f + 0.5f) : -1; }

static void applyRequest(GammaChannel &ch, int32_t p) {
    if (p < ch.minimum || p > ch.maximum) return;
    if (p == 100 && !ch.needsRestore) { ch.retryRestore.store(false); return; }
    if (p == 100) ch.retryRestore.store(true);
    OSDynLoad_Module module = nullptr;
    if (OSDynLoad_Acquire("gx2.rpl", &module) != OS_DYNLOAD_OK || !module) {
        ch.status.store(-2); return;
    }
    void *getAddr = nullptr, *setAddr = nullptr;
    if (OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, ch.getName, &getAddr) != OS_DYNLOAD_OK || !getAddr ||
        OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, ch.setName, &setAddr) != OS_DYNLOAD_OK || !setAddr) {
        ch.status.store(-3); OSDynLoad_Release(module); return;
    }
    auto getGamma = reinterpret_cast<GetGamma>(getAddr);
    auto setGamma = reinterpret_cast<SetGamma>(setAddr);
    // The user's gx2.rpl getter ch.writes one float through r3; setter forwards f1 to AVM.
    if (!ch.needsRestore) {
        float value = 0.0f;
        getGamma(&value);
        if (!validTarget(value)) { ch.status.store(-4); OSDynLoad_Release(module); return; }
        ch.baseline = value;
        ch.baseMilli.store(milli(value));
    }
    float candidate = p == 100 ? ch.baseline : ch.baseline * (static_cast<float>(p) / 100.0f);
    if (!validTarget(candidate)) { ch.status.store(-5); OSDynLoad_Release(module); return; }
    // Even a failed setter may have changed internal state; keep the ch.baseline for recovery.
    ch.needsRestore = true;
    const int result = setGamma(candidate);
    ch.writes.fetch_add(1);
    ch.status.store(result);
    float observed = 0.0f;
    getGamma(&observed);
    ch.readMilli.store(milli(observed));
    if (p == 100 && result == 1 && validRead(observed) && std::fabs(observed - ch.baseline) <= 0.005f) {
        ch.needsRestore = false;
        ch.retryRestore.store(false);
    }
    OSDynLoad_Release(module);
}

// Experimental, bounded GPU preview. Never write into a game-owned surface.
struct ColorChannel {
    std::atomic<bool> enabled{false}, armed{false};
    std::atomic<int32_t> saturation{100}, contrast{100}, brightness{100}, black{100};
    std::atomic<uint32_t> done{0}, ms{0}, width{0}, height{0}, format{0};
    std::atomic<int32_t> status{0};
};
static ColorChannel tvColor, drcColor;
static std::atomic_flag colorBusy = ATOMIC_FLAG_INIT;
static std::atomic<bool> gpuFault{false};
// First failed GPU fence, retained for the lifetime of the fault latch.
static std::atomic<int32_t> firstGPUFault{0};
// Opt-in TV-only scratch reuse; no allocations before an actual preview.
static constexpr FixedFlag reuseTVBuffers{true};
static constexpr DiscardedCounter scratchHits{0}, scratchMisses{0};
static constexpr FixedFlag reuseTVShaders{true};
// Opt-in: only omit CPU writeback on already fenced, same-thread scratch reuse.
// First allocation, GPU invalidates, and readback invalidation remain.
static constexpr FixedFlag skipCachedFlush{true};
// Opt-in only on a same-thread TV scratch AND shader cache hit. Do not
// skip any wait that guards copy, draw, context setup/restore, or resource lifetime.
static constexpr FixedFlag batchTVState{true};
static constexpr DiscardedCounter batchedFrames{0}, stateSetupUs{0};
// Opt-in: sample the current TV scan surface as a texture, never as the draw target.
static constexpr FixedFlag directTVTexture{true};
static constexpr DiscardedCounter directTVFrames{0}, scanUse{0};
// Copy sequence numbers already filtered at a context-unbind boundary.
// A later copy invalidates this coverage, even if it is in the same frame.
static uint32_t tvPreCopy = 0, drcPreCopy = 0;
static bool coveredCopy(uint32_t filtered, uint32_t copies, bool safe, bool contended, bool sameThread) {
    return filtered && filtered == copies && safe && !contended && sameThread;
}
// Preview controls; tested TV optimizations default to enabled.
static constexpr FixedFlag skipTVReadback{true};
static constexpr FixedFlag detailedTiming{false};
static constexpr FixedFlag fastCachedFence{true}, fastResumeEnabled{true}, compactFences{true};
static constexpr DiscardedCounter compactSkipsTV{0}, compactSkipsDRC{0};
static constexpr FixedFlag queueCopyFence{true};
static constexpr FixedFlag firstReadyFrame{true}, fusedColorMath{true};
// Separate opt-outs for the new experiments; leave cold boot and GPU ordering
// unchanged unless the corresponding optional experiment is selected.
static constexpr FixedFlag zeroDelayResume{true}, quickGameStart{true}, deferInitialFence{true};
// v0.9.36: independently reversible experiments. Cold Home remains unchanged.
static constexpr FixedFlag gammaBeforeSwap{true}, rapidGameStart{true}, compactFinalFence{true}, leanScratchInput{true}, leanTelemetry{true};
static constexpr FixedFlag queueDrawCompletion{true};
// Consolidated paired completion policy.
static constexpr FixedFlag pairedOutputFence{true};
static std::atomic<uint32_t> pairedFrames{0}, pairedFallbacks{0}, pairedSampleUs{0};
static std::atomic<uint32_t> scanQuerySaves{0};
static constexpr DiscardedCounter queuedDrawTV{0}, queuedDrawDRC{0};
static constexpr FixedFlag firstGameFrame{true};
static constexpr DiscardedCounter validatedStarts{0}, partialResumeOpens{0};
static constexpr DiscardedCounter gammaPreWrites{0}, rapidOpeningFrames{0}, finalSkipsTV{0}, finalSkipsDRC{0}, stagingReleaseTV{0}, stagingReleaseDRC{0}, stagingRebuilds{0};
static constexpr DiscardedCounter earlyRearms{0}, initialSkipsTV{0}, initialSkipsDRC{0};
static constexpr DiscardedCounter firstReadyCount{0}, instantFG{0}, instantAroma{0}, fusedTV{0}, fusedDRC{0};
static constexpr FixedFlag fastLevels{true}, cacheTextureRegs{true};
static constexpr DiscardedCounter fastLevelsTV{0}, fastLevelsDRC{0}, textureHitsTV{0}, textureHitsDRC{0};
static std::atomic<uint32_t> samplePassTV{0}, samplePassDRC{0};
static constexpr DiscardedCounter queueSkipsTV{0}, queueSkipsDRC{0};
static std::atomic<bool> menuFastEligible{false};
static constexpr DiscardedCounter cachedFenceSkipsTV{0}, cachedFenceSkipsDRC{0};
// User settings are permanent; rendering arming is application-local.
static std::atomic<bool> rearmRequested{false};
static std::atomic<int32_t> storageLoadStatus{0}, storageSaveStatus{0};
static void rearmFiltersLocked();
static constexpr DiscardedCounter dualAttempts{0}, dualCompleted{0};


// Optional TV-only menu hand-off delay; no change to GPU commands.
static constexpr FixedFlag tvStartupGuard{true};
static constexpr uint32_t tvWarmupFrames = 8;
static uint32_t tvWarmupStreak = 0;
static bool tvStartupReady = false;
// Mandatory transition gate: no filtering or gamma before ordinary rendering
// has settled. Unlike the optional per-screen manual guard this covers both
// outputs and all GPU paths, including legacy DRC.
static std::atomic<bool> titleForeground{false}, titleGateReady{false}, foregroundRearm{false}, menuActive{false};
struct WarmupPolicy { uint32_t ms, frames; };
static constexpr WarmupPolicy homePolicy{3000, 90}, gamePolicy{1500, 45}, otherPolicy{3000, 90};
// v0.9.35: a completed game or Home can use an aggressive same-title foreground resume.
// Never use this policy for cold starts or a release during an unfinished gate.
static constexpr WarmupPolicy gameResumePolicy{17, 2}, zeroResumePolicy{0, 1}, quickGamePolicy{500, 15}, rapidGamePolicy{100, 6};
static constexpr bool isQuickStartPolicy(uint32_t ms) { return ms == quickGamePolicy.ms || ms == rapidGamePolicy.ms; }
static constexpr bool isResumePolicy(uint32_t ms) { return ms == gameResumePolicy.ms || ms == zeroResumePolicy.ms; }
// The same-title fast path still validates the current output before drawing.
static constexpr uint32_t resumeOutputWarmupFrames = 0;
static std::atomic<bool> fastOutputWarmup{false};
static constexpr bool mayFilterOpeningFrame(bool wasReady, bool ready, bool fast, bool enabled, bool healthy) {
    return !wasReady && ready && fast && enabled && healthy;
}
static constexpr bool isGameTitle(uint64_t id) { return (id >> 32) == 0x00050000ULL; }
static constexpr bool isHomeTitle(uint64_t id) { return id == 0x0005001010040000ULL || id == 0x0005001010040100ULL || id == 0x0005001010040200ULL; }
static constexpr WarmupPolicy policyForResume(uint64_t id, bool readyBeforeRelease, bool faultOrMenu, bool zero = false) {
    if ((isGameTitle(id) || isHomeTitle(id)) && readyBeforeRelease && !faultOrMenu) return zero ? zeroResumePolicy : gameResumePolicy;
    return isGameTitle(id) ? gamePolicy : otherPolicy;
}
static std::atomic<bool> resumeEligible{false}, resumeCopyHazard{false};
static std::atomic<bool> startupInterrupted{false};
static constexpr DiscardedCounter startupRestarts{0};
static constexpr WarmupPolicy policyForTitle(uint64_t id) {
    if (isHomeTitle(id))
        return homePolicy;
    return isGameTitle(id) ? gamePolicy : otherPolicy;
}
static constexpr WarmupPolicy policyForStart(uint64_t id, bool quick, bool rapid = false) {
    return quick && isGameTitle(id) ? (rapid ? rapidGamePolicy : quickGamePolicy) : policyForTitle(id);
}
// Only preserve a quick startup interrupted before its gate became ready.
// A completed title that lost its proof must still take the conservative path.
static constexpr WarmupPolicy policyForInterruptedStart(uint64_t id, bool interrupted, bool unsafe, bool quick, bool rapid, WarmupPolicy fallback) {
    return interrupted && !unsafe && quick && isGameTitle(id) ? policyForStart(id, quick, rapid) : fallback;
}
static std::atomic<uint32_t> titleWarmupMs{otherPolicy.ms}, titleWarmupFrames{otherPolicy.frames};
static constexpr uint32_t titleMaxGapMs = 250, resumeGapMs = 1000;
// Only touched while holding colorBusy on the render path or at a title boundary.
static OSTime lastMainSwap = 0;
static constexpr DiscardedCounter resumeGaps{0}, foregroundReturns{0};
// Title-local diagnostics survive menu rearming and foreground transitions.
static constexpr DiscardedCounter foregroundReleases{0}, duplicateAcquires{0}, gateOpens{0};
static constexpr DiscardedCounter tvUnsafeCopies{0}, drcUnsafeCopies{0}, tvUnsupported{0}, drcUnsupported{0};
// Title-local counters survive rearming by opening/closing Aroma's menu.

static constexpr DiscardedCounter tvMissingTitle{0}, drcMissingTitle{0}, tvContextTitle{0}, drcContextTitle{0};
static constexpr DiscardedCounter tvPassed{0}, drcPassed{0}, gatedSwaps{0};
static std::atomic<bool> tvCopyContended{false}, drcCopyContended{false};
// Only accept primary scan targets, including the firmware's combined mask.
// A second submission on the same thread overwrites the same back-buffer slot.
static bool primaryMask(uint32_t mask) { return mask == 1u || mask == 4u || mask == 5u; }
static bool extendCopySafety(uint32_t count, bool safe, bool sameThread, bool nextSafe) {
    return nextSafe && (count == 0 || (safe && sameThread));
}
static OSTime titleStableSince = 0, titleLastEligible = 0;
static uint32_t titleStreak = 0;
static constexpr DiscardedCounter titleWaitMs{0}, titleEligible{0};
static constexpr uint32_t outputWarmup(bool fastResume, bool rapid, uint32_t normal) {
    return fastResume ? 0u : (rapid && normal > 2u ? 2u : normal);
}
static bool rapidStartActive() {
    return titleWarmupMs.load() == rapidGamePolicy.ms && quickGameStart.load() && rapidGameStart.load();
}
static void resetTitleProgress() {
    titleStableSince = 0; titleLastEligible = 0; titleStreak = 0;
    titleWaitMs.store(0); titleEligible.store(0);
}
static bool canFilter() { return titleForeground.load() && titleGateReady.load() && !foregroundRearm.load() && !menuActive.load(); }
// A render pause alone is not a foreground transition. Count it once, but
// don't restart both filters. The current frame must still pass all of the
// existing copy, context, surface and GPU fence checks before any GPU work.
// Real foreground release/acquisition still suspends and rearms the gate.
static void checkRenderGapLocked(OSTime now) {
    if (canFilter() && lastMainSwap && now > lastMainSwap &&
        OSTicksToMilliseconds(now - lastMainSwap) > resumeGapMs) {
        resumeGaps.fetch_add(1, std::memory_order_relaxed);
        lastMainSwap = now;
    }
}
static void resetTVWarmupStreak() { tvWarmupStreak = 0; }
static constexpr DiscardedCounter tvWarmupSkipped{0};
// Opt-in: keep the final TV copy inside the private GX2 context, then restore.
static constexpr FixedFlag restoreTVLast{true};
// DRC-only experimental scan path. TV logic remains separate.
static constexpr FixedFlag drcAtSwap{true};
// Separate DRC-only caches. Only used on the swap path; legacy DRC remains uncached.
static constexpr FixedFlag reuseDRCBuffers{true}, reuseDRCShaders{true};
static constexpr DiscardedCounter drcScratchHits{0}, drcScratchMisses{0};
static constexpr DiscardedCounter drcShaderHits{0}, drcShaderMisses{0};
static constexpr DiscardedCounter drcStageCopy{0}, drcStageSetup{0}, drcStageDraw{0}, drcStagePresent{0};
// Independent DRC optimizations, restricted to the fenced swap-path caches.
static constexpr FixedFlag skipDRCFlush{true}, batchDRCState{true}, directDRCTexture{true};
static constexpr DiscardedCounter drcFlushSkips{0}, drcInitialWaitUs{0}, drcFlushUs{0}, drcCopyUs{0};
static constexpr DiscardedCounter drcBatchedFrames{0}, drcStateSetupUs{0}, drcDirectFrames{0};
static void resetDRCReuseDiag() {
    drcScratchHits.store(0); drcScratchMisses.store(0);
    drcShaderHits.store(0); drcShaderMisses.store(0);
    drcStageCopy.store(0); drcStageSetup.store(0); drcStageDraw.store(0); drcStagePresent.store(0);
    drcFlushSkips.store(0); drcInitialWaitUs.store(0); drcFlushUs.store(0); drcCopyUs.store(0);
    drcBatchedFrames.store(0); drcStateSetupUs.store(0); drcDirectFrames.store(0);
}
// Separate software gamma: never change the TV shader or combine with hardware gamma.
static std::atomic<int32_t> drcShaderGamma{100};
static int32_t activeDRCShaderGamma() {
    return drcAtSwap.load() ? drcShaderGamma.load() : 100;
}
static bool neutral(const ColorChannel &c) {
    return c.saturation.load() == 100 && c.contrast.load() == 100 &&
        c.brightness.load() == 100 && c.black.load() == 100 &&
        (&c != &drcColor || activeDRCShaderGamma() == 100);
}
static uint32_t drcCopies = 0;
static OSThread *drcCopyThread = nullptr;
static bool drcCopySafe = false;

static constexpr DiscardedCounter drcTile{0}, drcUse{0};
// Optional DRC-only startup gate: let the menu hand-off settle before drawing.
static constexpr FixedFlag drcStartupGuard{true};
static constexpr uint32_t drcWarmupFrames = 3;
static uint32_t drcWarmupStreak = 0;
static bool drcStartupReady = false;

static void resetDRCDiag() {
    drcCopies = 0; drcCopyThread = nullptr; drcCopySafe = false; drcCopyContended.store(false);
    drcTile.store(0); drcUse.store(0);
    drcWarmupStreak = 0; drcStartupReady = false;
}
static void resetTVDiag() {
    resetTVWarmupStreak(); tvStartupReady = false; tvWarmupSkipped.store(0);
}
static constexpr DiscardedCounter flushSkips{0}, initialWaitUs{0}, flushUs{0}, copyUs{0};
static constexpr DiscardedCounter shaderHits{0}, shaderMisses{0};
static constexpr DiscardedCounter stageCopy{0}, stageSetup{0}, stageDraw{0}, stagePresent{0};
static void stopColor(ColorChannel &ch, int status) {
    ch.status.store(status); ch.armed.store(false);
}
static bool supported(const GX2ColorBuffer &b) {
    const auto &s = b.surface;
    return s.image && s.dim == GX2_SURFACE_DIM_TEXTURE_2D && s.depth == 1 &&
        s.width > 0 && s.height > 0 && s.width <= 1920 && s.height <= 1080 &&
        s.aa == GX2_AA_MODE1X && b.viewMip == 0 && b.viewFirstSlice == 0 && b.viewNumSlices == 1 &&
        (s.format == GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8 || s.format == GX2_SURFACE_FORMAT_SRGB_R8_G8_B8_A8) &&
        (s.tileMode == GX2_TILE_MODE_LINEAR_ALIGNED || s.tileMode == GX2_TILE_MODE_TILED_1D_THIN1 || s.tileMode == GX2_TILE_MODE_TILED_2D_THIN1);
}
static bool validScan(const GX2ColorBuffer &scan) {
    return supported(scan) && (static_cast<uint32_t>(scan.surface.use) & 8u) &&
        scan.surface.imageSize && scan.surface.imageSize <= 12u*1024u*1024u &&
        scan.surface.pitch >= scan.surface.width && scan.surface.mipLevels == 1;
}
static constexpr auto resourceFlags = static_cast<GX2RResourceFlags>(
    GX2R_RESOURCE_BIND_COLOR_BUFFER | GX2R_RESOURCE_BIND_TEXTURE |
    GX2R_RESOURCE_USAGE_CPU_READ | GX2R_RESOURCE_USAGE_CPU_WRITE |
    GX2R_RESOURCE_USAGE_GPU_READ | GX2R_RESOURCE_USAGE_GPU_WRITE | GX2R_RESOURCE_USAGE_FORCE_MEM2);
static bool createScratch(GX2ColorBuffer &dst, const GX2Surface &src, GX2TileMode tile) {
    auto &s = dst.surface;
    s.dim = GX2_SURFACE_DIM_TEXTURE_2D; s.width = src.width; s.height = src.height;
    s.depth = 1; s.mipLevels = 1; s.format = src.format; s.aa = GX2_AA_MODE1X;
    s.tileMode = tile; s.resourceFlags = resourceFlags;
    GX2CalcSurfaceSizeAndAlignment(&s);
    if (!s.imageSize || s.imageSize > 12u * 1024u * 1024u || s.tileMode != tile) return false;
    if (!GX2RCreateSurface(&s, resourceFlags)) return false;
    dst.viewMip = 0; dst.viewFirstSlice = 0; dst.viewNumSlices = 1;
    GX2InitColorBufferRegs(&dst);
    return true;
}
static void destroyScratch(GX2ColorBuffer &b) {
    if (b.surface.image) GX2RDestroySurfaceEx(&b.surface, GX2R_RESOURCE_BIND_NONE);
}
// Own only scratch surfaces, never the game's scan buffer. Access under colorBusy
// on the same graphics thread. A successful final fence is required for reuse/free.
struct TVScratchCache {
    GX2ColorBuffer input{}, output{};
    OSThread *owner = nullptr;
    bool ready = false;
    uint32_t directStreak = 0;
};
static TVScratchCache tvScratch{}, drcScratch{};
static void freeScratch(TVScratchCache &cache) {
    destroyScratch(cache.input);
    destroyScratch(cache.output);
    cache = {};
}
static bool scratchMatches(const TVScratchCache &cache, const GX2Surface &s) {
    const auto &i = cache.input.surface;
    const auto &o = cache.output.surface;
    return cache.ready && o.image &&
        (!i.image || (i.width == s.width && i.height == s.height && i.format == s.format &&
        i.tileMode == GX2_TILE_MODE_LINEAR_ALIGNED)) &&
        o.width == s.width && o.height == s.height && o.format == s.format &&
        o.tileMode == s.tileMode;
}
static bool retireStaging(TVScratchCache &cache, bool eligible) {
    if (!eligible) { cache.directStreak = 0; return false; }
    if (cache.directStreak < 64u) ++cache.directStreak;
    if (cache.directStreak == 64u && cache.input.surface.image) {
        destroyScratch(cache.input); cache.input = {}; return true;
    }
    return false;
}
static void rememberGPUFault(ColorChannel &ch, int32_t stage) {
    // Negative TV stage; DRC offset by -100; -90 is the paired TV fence.
    int32_t empty = 0;
    const int32_t code = stage - (&ch == &drcColor ? 100 : 0);
    firstGPUFault.compare_exchange_strong(empty, code, std::memory_order_relaxed);
}
static void failGPU(ColorChannel &ch) {
    // An unsuccessful fence does not establish that GPU memory can be freed.
    // Deliberately retain the outstanding allocation(s); disable all previews until reboot.
    gpuFault.store(true); stopColor(ch, -5);
    tvColor.armed.store(false); drcColor.armed.store(false);
}
// A swap flips scan buffers, not the GX2 context. Track the observed binding
// on the GX2 main core until an explicit unbind or a lifecycle invalidation.
// Never use a last-non-null pointer after an unbind, or cross a foreground epoch.
static GX2ContextState *observedContext = nullptr;
static OSThread *observedThread = nullptr;
static std::atomic<uint32_t> contextEpoch{1};
static uint32_t observedEpoch = 0;
static bool contextExplicitNull = false;
// Diagnostic counters are telemetry only; increments need no GPU/lifecycle ordering.

static constexpr DiscardedCounter preUnbindTV{0}, preUnbindDRC{0}, nullMissTV{0}, nullMissDRC{0};
static void invalidateContext() { contextEpoch.fetch_add(1, std::memory_order_acq_rel); }
static bool onGraphicsCore() { return static_cast<int>(OSGetCoreId()) == GX2GetMainCoreId(); }
static void observeBinding(GX2ContextState *state, uint32_t epoch, bool valid) {
    observedContext = valid ? state : nullptr;
    observedThread = valid ? OSGetCurrentThread() : nullptr;
    observedEpoch = epoch;
    contextExplicitNull = valid && !state;
}
static bool knownNullBinding() {
    return onGraphicsCore() && observedEpoch == contextEpoch.load(std::memory_order_acquire) &&
        observedThread == OSGetCurrentThread() && contextExplicitNull;
}
static void beforeContextUnbind();
DECL_FUNCTION(void, GX2SetContextState, GX2ContextState *state) {
    const bool main = onGraphicsCore();
    const uint32_t epoch = contextEpoch.load(std::memory_order_acquire);
    // The existing application context is still bound here. Filter only
    // completed, validated scan copies, then let the original unbind run.
    if (main && !state && titleForeground.load() && !GX2GetDisplayListWriteStatus())
        beforeContextUnbind();
    real_GX2SetContextState(state);
    if (main) {
        const bool valid = titleForeground.load() && !GX2GetDisplayListWriteStatus() &&
            epoch == contextEpoch.load(std::memory_order_acquire);
        observeBinding(state, epoch, valid);
    }
}
WUPS_MUST_REPLACE_FOR_PROCESS(GX2SetContextState, WUPS_LOADER_LIBRARY_GX2,
    GX2SetContextState, WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
DECL_FUNCTION(void, GX2SetupContextStateEx, GX2ContextState *state, BOOL flags) {
    const bool main = onGraphicsCore();
    const uint32_t epoch = contextEpoch.load(std::memory_order_acquire);
    real_GX2SetupContextStateEx(state, flags);
    if (main) {
        const bool valid = titleForeground.load() && !GX2GetDisplayListWriteStatus() &&
            epoch == contextEpoch.load(std::memory_order_acquire);
        observeBinding(state, epoch, valid);
    }
}
WUPS_MUST_REPLACE_FOR_PROCESS(GX2SetupContextStateEx, WUPS_LOADER_LIBRARY_GX2,
    GX2SetupContextStateEx, WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
// An explicit GPU shutdown/reset invalidates the observed binding, regardless
// of which thread called it. No GPU work or pointer access in these hooks.
DECL_FUNCTION(void, GX2Shutdown) {
    invalidateContext();
    real_GX2Shutdown();
    invalidateContext();
}
WUPS_MUST_REPLACE_FOR_PROCESS(GX2Shutdown, WUPS_LOADER_LIBRARY_GX2,
    GX2Shutdown, WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
DECL_FUNCTION(void, GX2ResetGPU, uint32_t unknown) {
    invalidateContext();
    real_GX2ResetGPU(unknown);
    invalidateContext();
}
WUPS_MUST_REPLACE_FOR_PROCESS(GX2ResetGPU, WUPS_LOADER_LIBRARY_GX2,
    GX2ResetGPU, WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);

// Standalone GFD loader: no WHBGfxInit, no replacement of the game's GX2 allocator.
// Exact descriptor snapshot, not an owned scan-buffer allocation. Entries are
// used only on the already validated, same-thread direct scan cache path.
struct TextureRegEntry {
    GX2Texture texture{};
    GX2Surface key{};
    uint32_t epoch = 0;
    bool valid = false;
};
static bool textureEntryMatches(const TextureRegEntry &e, const GX2Surface &s, uint32_t epoch) {
    return e.valid && e.epoch == epoch && std::memcmp(&e.key, &s, sizeof(s)) == 0;
}
static void initSourceTexture(GX2Texture &tex, const GX2Surface &source) {
    tex = {};
    tex.surface = source;
    tex.viewFirstMip = 0; tex.viewNumMips = 1; tex.viewFirstSlice = 0; tex.viewNumSlices = 1;
    tex.compMap = GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_A);
    GX2InitTextureRegs(&tex);
}
struct ShaderResources {
    GX2VertexShader *vs = nullptr;
    GX2PixelShader *ps = nullptr;
    GX2RBuffer vsProgram{}, psProgram{}, fetchProgram{}, vertexBuffer{};
    GX2ContextState *ctx = nullptr;
    GX2FetchShader fetch{};
    GX2Sampler sampler{};
    uint32_t samplerUnit = 0;
    uint32_t vertexStride = 8 * sizeof(float);
    TextureRegEntry textures[2]{};
    unsigned nextTexture = 0;
};
static void freeGpuAllocation(void *p) {
    if (p) MEMFreeToDefaultHeap(p);
}
static void destroyBuffer(GX2RBuffer &b) {
    if (b.buffer) GX2RDestroyBufferEx(&b, GX2R_RESOURCE_BIND_NONE);
    b = {};
}
static void freeShaders(ShaderResources &r) {
    destroyBuffer(r.vsProgram); destroyBuffer(r.psProgram);
    destroyBuffer(r.fetchProgram); destroyBuffer(r.vertexBuffer);
    freeGpuAllocation(r.vs); freeGpuAllocation(r.ps); freeGpuAllocation(r.ctx);
    r = {};
}
// Own resources only for a single preview on its graphics thread. A successful
// final checkpoint makes them idle. Never retain a game-owned context pointer.
struct TVShaderCache {
    ShaderResources resources{};
    OSThread *owner = nullptr;
    int sat = -1, con = -1, gamma = -1, brightness = -1, black = -1;
    bool fused = false;
    unsigned kind = 0;
    bool ready = false;
};
static TVShaderCache tvShaders{}, drcShaders{};
static void freeShaderCache(TVShaderCache &cache) {
    freeShaders(cache.resources);
    cache = {};
}
static bool createBuffer(GX2RBuffer &b, GX2RResourceFlags bind, uint32_t elem, uint32_t count) {
    b.flags = bind | GX2R_RESOURCE_USAGE_CPU_READ | GX2R_RESOURCE_USAGE_CPU_WRITE |
        GX2R_RESOURCE_USAGE_GPU_READ | GX2R_RESOURCE_USAGE_FORCE_MEM2;
    b.elemSize = elem; b.elemCount = count;
    return GX2RCreateBuffer(&b);
}
// Fast variants preserve the original clamp order unless gain >= 1 and
// gamma is neutral, in which case clamp(clamp(x)*gain)==clamp(x*gain).
static constexpr unsigned fastShaderKind(bool fused, bool enabled, int gamma, int brightness, int black) {
    if (!fused || !enabled) return 0;
    const bool levels = brightness != 100 || black != 100;
    if (!levels) return gamma == 50 ? 5 : 0;
    if (gamma == 50) return 4;
    if (gamma == 100) return brightness >= 100 ? 3 : 2;
    return 1;
}
static bool writeShaderVertices(ShaderResources &r, int sat, int con, int gamma, int brightness, int black, bool fused) {
    const bool levels = brightness != 100 || black != 100;
    const float a = sat / 100.0f, b = con / 100.0f;
    const float exponent = gamma == 100 ? 0.0f : 100.0f / static_cast<float>(gamma);
    const float x = fused ? a*b : a, y = fused ? (1.0f-a)*b : b, bias = fused ? 0.5f*(1.0f-b) : 0.0f;
    const float vertices[] = {-1,1,0,0,x,y,exponent,bias, 3,1,2,0,x,y,exponent,bias, -1,-3,0,2,x,y,exponent,bias};
    const float gain = brightness / 100.0f, lift = (black - 100) / 100.0f;
    const float expLevels = 100.0f / static_cast<float>(gamma);
    const float levelVertices[] = {
        -1,1,0,0,x,y,expLevels,bias,gain,lift,1.0f-lift,0,
         3,1,2,0,x,y,expLevels,bias,gain,lift,1.0f-lift,0,
        -1,-3,0,2,x,y,expLevels,bias,gain,lift,1.0f-lift,0};
    void *verts = GX2RLockBufferEx(&r.vertexBuffer, GX2R_RESOURCE_BIND_NONE);
    if (!verts) return false;
    if (levels) std::memcpy(verts, levelVertices, sizeof(levelVertices));
    else std::memcpy(verts, vertices, sizeof(vertices));
    GX2RUnlockBufferEx(&r.vertexBuffer, GX2R_RESOURCE_BIND_NONE);
    return true;
}
static bool loadShaders(ShaderResources &r, int sat, int con, int gamma, int brightness, int black, bool fused, unsigned fastKind) {
    const bool levels = brightness != 100 || black != 100;
    const unsigned attrCount = levels ? 3 : 2;
    const unsigned floatsPerVertex = levels ? 12 : 8;
    r.vertexStride = floatsPerVertex * sizeof(float);
    const void *gsh = fused ? (levels ? (gamma == 100 ? static_cast<const void *>(levels_linear_fused_gsh) : static_cast<const void *>(levels_fused_gsh)) :
        (gamma == 100 ? static_cast<const void *>(filter_fused_gsh) : static_cast<const void *>(gamma_fused_gsh))) : levels ? (gamma == 100 ? static_cast<const void *>(levels_linear_gsh) : static_cast<const void *>(levels_gsh)) :
        (gamma == 100 ? static_cast<const void *>(filter_gsh) : static_cast<const void *>(gamma_gsh));
    switch (fastKind) {
        case 1: gsh = levels_fast_gsh; break;
        case 2: gsh = levels_linear_fast_gsh; break;
        case 3: gsh = levels_linear_bright_gsh; break;
        case 4: gsh = levels_square_fast_gsh; break;
        case 5: gsh = gamma_square_fast_gsh; break;
        default: break;
    }
    if (GFDGetVertexShaderCount(gsh) != 1 || GFDGetPixelShaderCount(gsh) != 1) return false;
    const auto vh = GFDGetVertexShaderHeaderSize(0, gsh), ph = GFDGetPixelShaderHeaderSize(0, gsh);
    const auto vb = GFDGetVertexShaderProgramSize(0, gsh), pb = GFDGetPixelShaderProgramSize(0, gsh);
    if (vh < sizeof(GX2VertexShader) || ph < sizeof(GX2PixelShader) || !vb || !pb ||
        vh > 65536 || ph > 65536 || vb > 65536 || pb > 65536) return false;
    r.vs = static_cast<GX2VertexShader *>(MEMAllocFromDefaultHeapEx(vh, 64));
    r.ps = static_cast<GX2PixelShader *>(MEMAllocFromDefaultHeapEx(ph, 64));
    r.ctx = static_cast<GX2ContextState *>(MEMAllocFromDefaultHeapEx(sizeof(GX2ContextState), GX2_CONTEXT_STATE_ALIGNMENT));
    if (!r.vs || !r.ps || !r.ctx) return false;
    std::memset(r.vs, 0, vh); std::memset(r.ps, 0, ph); std::memset(r.ctx, 0, sizeof(*r.ctx));
    if (!createBuffer(r.vsProgram, GX2R_RESOURCE_BIND_SHADER_PROGRAM, vb, 1) ||
        !createBuffer(r.psProgram, GX2R_RESOURCE_BIND_SHADER_PROGRAM, pb, 1)) return false;
    void *vp = GX2RLockBufferEx(&r.vsProgram, GX2R_RESOURCE_BIND_NONE);
    if (!vp) return false;
    bool loaded = GFDGetVertexShader(r.vs, vp, 0, gsh);
    GX2RUnlockBufferEx(&r.vsProgram, GX2R_RESOURCE_BIND_NONE);
    if (!loaded) return false;
    void *pp = GX2RLockBufferEx(&r.psProgram, GX2R_RESOURCE_BIND_NONE);
    if (!pp) return false;
    loaded = GFDGetPixelShader(r.ps, pp, 0, gsh);
    GX2RUnlockBufferEx(&r.psProgram, GX2R_RESOURCE_BIND_NONE);
    if (!loaded) return false;
    // Bind the GX2R descriptors after GFD has populated the shader headers.
    r.vs->gx2rBuffer = r.vsProgram;
    r.ps->gx2rBuffer = r.psProgram;
    if (r.vs->program != vp || r.ps->program != pp ||
        r.vs->size > vb || r.ps->size > pb || !r.vs->size || !r.ps->size ||
        r.vs->mode != GX2_SHADER_MODE_UNIFORM_BLOCK ||
        r.ps->mode != GX2_SHADER_MODE_UNIFORM_BLOCK ||
        r.vs->attribVarCount != attrCount || r.ps->samplerVarCount != 1 ||
        r.vs->uniformBlockCount || r.ps->uniformBlockCount) return false;
    r.samplerUnit = r.ps->samplerVars[0].location;
    if (r.samplerUnit >= 16) return false;
    GX2InitSampler(&r.sampler, GX2_TEX_CLAMP_MODE_CLAMP, GX2_TEX_XY_FILTER_MODE_POINT);
    GX2AttribStream streams[3]{};
    const char *names[] = {"aPositionUV", "aParams", "aLevels"};
    for (unsigned i = 0; i < attrCount; ++i) {
        bool found = false;
        for (unsigned j = 0; j < r.vs->attribVarCount; ++j) {
            if (std::strcmp(r.vs->attribVars[j].name, names[i]) != 0) continue;
            streams[i].location = r.vs->attribVars[j].location;
            found = true; break;
        }
        if (!found) return false;
        streams[i].buffer = 0; streams[i].offset = i * 16;
        streams[i].format = GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32;
        streams[i].type = GX2_ATTRIB_INDEX_PER_VERTEX;
        streams[i].mask = GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W);
        streams[i].endianSwap = GX2_ENDIAN_SWAP_DEFAULT;
    }
    const auto fs = GX2CalcFetchShaderSizeEx(attrCount, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
    if (!fs || fs > 65536 || !createBuffer(r.fetchProgram, GX2R_RESOURCE_BIND_SHADER_PROGRAM, fs, 1) ||
        !createBuffer(r.vertexBuffer, GX2R_RESOURCE_BIND_VERTEX_BUFFER, r.vertexStride, 3)) return false;
    auto *fp = static_cast<uint8_t *>(GX2RLockBufferEx(&r.fetchProgram, GX2R_RESOURCE_BIND_NONE));
    if (!fp) return false;
    GX2InitFetchShaderEx(&r.fetch, fp, attrCount, streams, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
    GX2RUnlockBufferEx(&r.fetchProgram, GX2R_RESOURCE_BIND_NONE);
    if (!writeShaderVertices(r, sat, con, gamma, brightness, black, fused)) return false;
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, r.vs->program, r.vs->size);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, r.ps->program, r.ps->size);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, fp, fs);
    return true;
}
static int contextError() {
    if (static_cast<int>(OSGetCoreId()) != GX2GetMainCoreId()) return -71;
    if (observedEpoch != contextEpoch.load(std::memory_order_acquire) || !observedContext) return -72;
    if (observedThread != OSGetCurrentThread()) return -73;
    return 0;
}
// Read at most 64 RGB samples from an owned, fenced linear surface.
static std::atomic<int32_t> tvBefore{-1}, tvAfter{-1};
static constexpr DiscardedCounter tvTile{0};
static int sampleChroma(const GX2Surface &s) {
    if (!s.image || !s.width || !s.height || s.pitch < s.width ||
        s.tileMode != GX2_TILE_MODE_LINEAR_ALIGNED ||
        uint64_t(s.pitch) * s.height * 4 > s.imageSize) return -1;
    DCInvalidateRange(s.image, s.imageSize);
    const auto *pixels = static_cast<const uint8_t *>(s.image);
    int colored = 0;
    for (unsigned y = 0; y < 8; ++y) for (unsigned x = 0; x < 8; ++x) {
        const uint32_t xx = (2*x+1)*s.width/16, yy = (2*y+1)*s.height/16;
        const auto *p = pixels + (size_t(yy)*s.pitch + xx)*4;
        int hi = p[0], lo = p[0];
        for (unsigned k = 1; k < 3; ++k) { if (p[k] > hi) hi=p[k]; if (p[k] < lo) lo=p[k]; }
        if (hi-lo > 8) ++colored;
    }
    return colored;
}
static constexpr bool skipCachedShaderFence(bool shaderHit, bool scratchHit, bool scanPath, bool measure, bool enabled) {
    return shaderHit && scratchHit && scanPath && !measure && enabled;
}
static constexpr bool compactFencePolicy(bool batch, bool direct, bool lateRestore, bool measure, bool profile, bool enabled) {
    return batch && direct && lateRestore && !measure && !profile && enabled;
}
static constexpr bool finalFencePolicy(bool compact, bool queued, bool deferred, bool cached, bool enabled) {
    return compact && queued && deferred && cached && enabled;
}
static constexpr bool queueDrawPolicy(bool finalMerge, bool direct, bool profile, bool measure, bool enabled) {
    return finalMerge && direct && !profile && !measure && enabled;
}
static bool filteredCopy(ColorChannel &ch, const GX2ColorBuffer *buffer, GX2ScanTarget target, void (*scanCopy)(const GX2ColorBuffer *, GX2ScanTarget),
                         GX2ColorBuffer *scanDestination = nullptr, bool *completed = nullptr, bool *batchPending = nullptr) {
    if (completed) *completed = false;
    if (batchPending) *batchPending = false;
    const bool tvScanPath = scanDestination && target == GX2_SCAN_TARGET_TV;
    const bool drcScanPath = scanDestination && target == GX2_SCAN_TARGET_DRC;
    if (!canFilter() || !ch.armed.load() || gpuFault.load()) return false;
    const auto now = OSGetSystemTime();
    if (!buffer || !supported(*buffer)) { stopColor(ch, -1); return false; }
    if (GX2GetDisplayListWriteStatus()) { stopColor(ch, -2); return false; }
    const int sat = ch.saturation.load(), con = ch.contrast.load();
    const int gamma = (&ch == &drcColor && scanDestination) ? activeDRCShaderGamma() : 100;
    const int brightness = ch.brightness.load(), black = ch.black.load();
    if (sat == 100 && con == 100 && gamma == 100 && brightness == 100 && black == 100) return false;
    if (const int error = contextError()) {
        stopColor(ch, error); return false;
    }
    GX2ContextState *gameContext = observedContext;
    auto *const currentThread = OSGetCurrentThread();
    if (sat < 0 || sat > 150 || con < 80 || con > 130 || gamma < 50 || gamma > 150 || brightness < 50 || brightness > 150 || black < 80 || black > 120) { stopColor(ch, -8); return false; }
    // This preview retains stage fences for diagnosis. Resources are freed after
    // success, retained on timeout until reboot; no CPU pixel processing.
    // A cached pass never uses the fallback descriptors. Construct them only
    // when the uncached path actually owns the corresponding resources.
    std::optional<GX2ColorBuffer> localInput, localOutput;
    std::optional<ShaderResources> localShaders;
    auto &shaderCache = drcScanPath ? drcShaders : tvShaders;
    auto &surfaceCache = drcScanPath ? drcScratch : tvScratch;
    auto &shaderHitCount = drcScanPath ? drcShaderHits : shaderHits;
    auto &shaderMissCount = drcScanPath ? drcShaderMisses : shaderMisses;
    auto &surfaceHitCount = drcScanPath ? drcScratchHits : scratchHits;
    auto &surfaceMissCount = drcScanPath ? drcScratchMisses : scratchMisses;
    const bool useShaderCache = ((tvScanPath && reuseTVShaders.load()) ||
                                 (drcScanPath && reuseDRCShaders.load())) &&
        (!shaderCache.owner || shaderCache.owner == currentThread);
    const bool fused = fusedColorMath.load(std::memory_order_relaxed);
    const bool fast = fastLevels.load(std::memory_order_relaxed);
    const unsigned fastKind = fastShaderKind(fused, fast, gamma, brightness, black);
    const bool shaderHit = useShaderCache && shaderCache.ready && shaderCache.fused == fused && shaderCache.kind == fastKind &&
        shaderCache.sat == sat && shaderCache.con == con && shaderCache.gamma == gamma &&
        shaderCache.brightness == brightness && shaderCache.black == black;
    // Do not touch the previous cache until we reach shader preparation below.
    ShaderResources &shaders = useShaderCache ? shaderCache.resources : localShaders.emplace();
    auto releaseShaders = [&](bool keep = false) {
        if (useShaderCache) {
            if (keep) shaderCache.ready = true;
            else freeShaderCache(shaderCache);
        } else freeShaders(shaders);
    };
    const bool profile = detailedTiming.load(std::memory_order_relaxed);
    auto mark = [&]() -> OSTime { return profile ? OSGetSystemTime() : OSTime{0}; };
    auto msBetween = [](OSTime start, OSTime end) {
        return static_cast<uint32_t>(OSTicksToMilliseconds(end - start));
    };
    const bool useCache = ((tvScanPath && reuseTVBuffers.load()) ||
                           (drcScanPath && reuseDRCBuffers.load())) &&
        (!surfaceCache.owner || surfaceCache.owner == currentThread);
    const bool hit = useCache && scratchMatches(surfaceCache, buffer->surface);
    if (useCache && !hit) {
        // Previous successful fence ensures old owned resources are idle.
        freeScratch(surfaceCache);
        surfaceCache.owner = currentThread;
        if (profile) surfaceMissCount.fetch_add(1);
    }
    if (profile && hit) surfaceHitCount.fetch_add(1);
    if (useCache) surfaceCache.ready = false;
    GX2ColorBuffer &input = useCache ? surfaceCache.input : localInput.emplace();
    GX2ColorBuffer &output = useCache ? surfaceCache.output : localOutput.emplace();
    auto releaseSurfaces = [&](bool keep = false) {
        if (useCache) {
            if (keep) surfaceCache.ready = true;
            else freeScratch(surfaceCache);
        } else {
            destroyScratch(input); destroyScratch(output);
        }
    };
    // A cold scratch cache may omit staging only if the existing shader is ready,
    // the source is the validated scan surface, and all original cold fences remain.
    const bool directEligible = (tvScanPath && directTVTexture.load()) || (drcScanPath && directDRCTexture.load());
    const bool scanTexture = scanDestination &&
        (static_cast<uint32_t>(buffer->surface.use) & 0xBu) == 0xBu &&
        buffer->surface.tileMode == GX2_TILE_MODE_TILED_2D_THIN1;
    if (!hit && (!createScratch(input, buffer->surface, GX2_TILE_MODE_LINEAR_ALIGNED) ||
        !createScratch(output, buffer->surface, buffer->surface.tileMode))) {
        releaseSurfaces(); stopColor(ch, -3); return false;
    }
    auto checkpoint = [&](int error) {
        if (GX2DrawDone()) return true;
        rememberGPUFault(ch, error);
        failGPU(ch);
        ch.status.store(error);
        ch.ms.store(static_cast<uint32_t>(OSTicksToMilliseconds(OSGetSystemTime() - now)));
        return false;
    };
    const bool direct = hit && shaderHit && directEligible && scanTexture &&
        buffer->surface.image != input.surface.image && buffer->surface.image != output.surface.image;
    if (profile && tvScanPath) scanUse.store(static_cast<uint32_t>(buffer->surface.use));
    // Read back the first direct frame as well as the first normal frame.
    const bool measure = tvScanPath && profile && !skipTVReadback.load() && (ch.done.load() == 0 ||
                                            (direct && directTVFrames.load() == 0));
    // A previous direct-only run may have released its idle input staging image.
    // Rebuild it before any fallback, readback or diagnostic use. Never alias output.
    const bool inputRebuilt = !input.surface.image && (!direct || measure || profile || !leanScratchInput.load(std::memory_order_relaxed));
    if (inputRebuilt) {
        if (!createScratch(input, buffer->surface, GX2_TILE_MODE_LINEAR_ALIGNED)) {
            releaseSurfaces(); stopColor(ch, -3); return false;
        }
        stagingRebuilds.fetch_add(1, std::memory_order_relaxed);
    }
    const bool verbose = profile || !leanTelemetry.load(std::memory_order_relaxed);
    const auto beforeWait = mark();
    const bool deferInitial = hit && deferInitialFence.load(std::memory_order_relaxed) && direct && !profile && !measure &&
        (tvScanPath ? skipCachedFlush.load() : skipDRCFlush.load()) &&
        fastCachedFence.load() && compactFences.load() && queueCopyFence.load() &&
        (tvScanPath ? (batchTVState.load() && restoreTVLast.load()) : batchDRCState.load());
    // Scratch and shader cache hits were fenced at the end of their last use.
    // Direct path performs no CPU pixel access; setup checkpoint -54 still
    // completes the original scan copy before sampling it. Experimental.
    if (deferInitial) { if (verbose) (tvScanPath ? initialSkipsTV : initialSkipsDRC).fetch_add(1, std::memory_order_relaxed); }
    else if (!checkpoint(-50)) return true;
    const auto beforeFlush = mark();
    // These private scratch images have no CPU writes on a cache hit.
    // Their previous GPU uses completed successfully before ready became true.
    if (tvScanPath && hit && skipCachedFlush.load()) {
        if (profile) flushSkips.fetch_add(1);
    } else if (drcScanPath && hit && skipDRCFlush.load()) {
        if (profile) drcFlushSkips.fetch_add(1);
    } else {
        DCFlushRange(output.surface.image, output.surface.imageSize);
        if (input.surface.image) DCFlushRange(input.surface.image, input.surface.imageSize);
    }
    if (inputRebuilt && hit && ((tvScanPath && skipCachedFlush.load()) || (drcScanPath && skipDRCFlush.load())))
        DCFlushRange(input.surface.image, input.surface.imageSize);
    const auto beforeCopy = mark();
    // GX2's TV scan-buffer initializer advertises texture, color, and scan use (0xB).
    // Do not assume other surfaces have these properties; fall back to the tested path.
    if (!direct || measure) {
        GX2CopySurface(&buffer->surface, 0, 0, &input.surface, 0, 0);
        if (!checkpoint(-51)) return true;
    }
    const GX2Surface &textureSource = direct ? buffer->surface : input.surface;
    if (profile && tvScanPath) {
        const auto afterCopy = mark();
        initialWaitUs.store(static_cast<uint32_t>(OSTicksToMicroseconds(beforeFlush - beforeWait)));
        flushUs.store(static_cast<uint32_t>(OSTicksToMicroseconds(beforeCopy - beforeFlush)));
        copyUs.store(static_cast<uint32_t>(OSTicksToMicroseconds(afterCopy - beforeCopy)));
    } else if (profile && drcScanPath) {
        const auto afterCopy = mark();
        drcInitialWaitUs.store(static_cast<uint32_t>(OSTicksToMicroseconds(beforeFlush - beforeWait)));
        drcFlushUs.store(static_cast<uint32_t>(OSTicksToMicroseconds(beforeCopy - beforeFlush)));
        drcCopyUs.store(static_cast<uint32_t>(OSTicksToMicroseconds(afterCopy - beforeCopy)));
    }
    if (measure) tvBefore.store(sampleChroma(input.surface));
    const auto copiedAt = mark();
    if (useShaderCache) {
        if (!shaderHit) {
            freeShaderCache(shaderCache);
            shaderCache.owner = currentThread;
            shaderCache.sat = sat; shaderCache.con = con; shaderCache.gamma = gamma;
            shaderCache.brightness = brightness; shaderCache.black = black; shaderCache.fused = fused; shaderCache.kind = fastKind;
            if (profile) shaderMissCount.fetch_add(1);
        } else if (profile) shaderHitCount.fetch_add(1);
        shaderCache.ready = false;
    }
    if (!shaderHit && !loadShaders(shaders, sat, con, gamma, brightness, black, fused, fastKind)) {
        if (!checkpoint(-55)) return true;
        releaseShaders(); releaseSurfaces(); stopColor(ch, -8); return false;
    }
    // A cache hit emits no shader uploads, and the previous initial/copy
    // checkpoint already finished GPU work. Keep the wait for all misses,
    // legacy DRC, diagnostic readback and when the optimization is disabled.
    if (skipCachedShaderFence(shaderHit, hit, tvScanPath || drcScanPath, measure, fastCachedFence.load())) {
        if (verbose) (tvScanPath ? cachedFenceSkipsTV : cachedFenceSkipsDRC).fetch_add(1, std::memory_order_relaxed);
    } else if (!checkpoint(-55)) return true;
    GX2Texture tex; // initSourceTexture fully initializes it on the uncached path.
    GX2Texture *texture = &tex;
    bool textureHit = false;
    if (direct && !measure && !profile && cacheTextureRegs.load(std::memory_order_relaxed)) {
        const uint32_t epoch = contextEpoch.load(std::memory_order_acquire);
        for (auto &entry : shaders.textures) {
            if (textureEntryMatches(entry, textureSource, epoch)) {
                texture = &entry.texture;
                textureHit = true;
                break;
            }
        }
        if (!textureHit) {
            auto &entry = shaders.textures[shaders.nextTexture++ % 2];
            // Previous uses have completed at the mandatory final fence.
            // Initialize the cached descriptor in place; no temporary copy.
            initSourceTexture(entry.texture, textureSource);
            // Compare a complete byte snapshot of the source descriptor, not
            // just dimensions; changed pitch, address, swizzle etc. miss.
            std::memcpy(&entry.key, &textureSource, sizeof(textureSource));
            entry.epoch = epoch; entry.valid = true;
            texture = &entry.texture;
        }
    } else initSourceTexture(tex, textureSource);
    // Immutable point/clamp sampler is initialized once per shader resource.
    // Firmware GX2SetupContextStateEx tests bit 1 to skip the cached shadow
    // display list, and bit 0 controls profiling. The setup itself binds the
    // new shadow state and initializes default registers. Do not replay a
    // newly created display list or redundantly reload the new context.
    constexpr BOOL noShadowDisplayList = static_cast<BOOL>(2);
    // Match the previously working fresh-context path: the context is reinitialized
    // from zero on every reuse, after the previous frame's final fence.
    if (shaderHit) std::memset(shaders.ctx, 0, sizeof(*shaders.ctx));
    DCFlushRange(shaders.ctx, sizeof(GX2ContextState));
    real_GX2SetupContextStateEx(shaders.ctx, noShadowDisplayList);
    if (!checkpoint(-54)) return true;
    // Confirm the firmware honored the flag before submitting a draw.
    if (shaders.ctx->shadowDisplayListSize != 0) {
        real_GX2SetContextState(gameContext);
        observedContext = gameContext; observedThread = currentThread;
        if (!checkpoint(-57)) return true;
        releaseShaders(); releaseSurfaces();
        stopColor(ch, -58); return false;
    }
    const bool batchState = hit && shaderHit &&
        ((tvScanPath && batchTVState.load()) || (drcScanPath && batchDRCState.load()));
    const bool lateRestore = scanDestination && (!tvScanPath || restoreTVLast.load());
    const bool compact = compactFencePolicy(batchState, direct, lateRestore, measure, profile, compactFences.load());
    auto countCompact = [&]() { if (verbose) (tvScanPath ? compactSkipsTV : compactSkipsDRC).fetch_add(1, std::memory_order_relaxed); };
    const auto stateStarted = mark();
    GX2Invalidate(GX2_INVALIDATE_MODE_TEXTURE | GX2_INVALIDATE_MODE_COLOR_BUFFER,
                  textureSource.image, textureSource.imageSize);
    GX2SetColorBuffer(&output, GX2_RENDER_TARGET_0);
    GX2SetViewport(0, 0, output.surface.width, output.surface.height, 0.0f, 1.0f);
    GX2SetScissor(0, 0, output.surface.width, output.surface.height);
    GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
    GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
    GX2SetAlphaTest(FALSE, GX2_COMPARE_FUNC_ALWAYS, 0.0f);
    GX2SetColorControl(GX2_LOGIC_OP_COPY, 0, FALSE, TRUE);
    const auto none = static_cast<GX2ChannelMask>(0);
    GX2SetTargetChannelMasks(GX2_CHANNEL_MASK_RGBA, none, none, none, none, none, none, none);
    if (!batchState && !checkpoint(-60)) return true;
    GX2SetShaderMode(GX2_SHADER_MODE_UNIFORM_BLOCK);
    if (!batchState && !checkpoint(-61)) return true;
    GX2SetFetchShader(&shaders.fetch);
    GX2SetVertexShader(shaders.vs);
    GX2SetPixelShader(shaders.ps);
    GX2SetPixelTexture(texture, shaders.samplerUnit);
    GX2SetPixelSampler(&shaders.sampler, shaders.samplerUnit);
    GX2RSetAttributeBuffer(&shaders.vertexBuffer, 0, shaders.vertexStride, 0);
    // Keep a fence before drawing even when the two intermediate state
    // checkpoints are coalesced. The draw has not yet been submitted.
    // State packets and the following draw are ordered on the same GX2 queue.
    // Keep the post-draw completion and all resource/context lifetime fences.
    if (compact) countCompact();
    else if (!checkpoint(-62)) return true;
    const auto setupAt = mark();
    if (tvScanPath) {
        if (profile) stateSetupUs.store(static_cast<uint32_t>(OSTicksToMicroseconds(setupAt - stateStarted)));
        if (profile && batchState) batchedFrames.fetch_add(1);
    } else if (drcScanPath) {
        if (profile) drcStateSetupUs.store(static_cast<uint32_t>(OSTicksToMicroseconds(setupAt - stateStarted)));
        if (profile && batchState) drcBatchedFrames.fetch_add(1);
    }
    // Experimental GPU queue-only path: submit draw, GPU invalidate, pixel
    // copy and restore in order, then wait at the existing final checkpoint.
    // No CPU access, no resource reuse/free until that checkpoint succeeds.
    const bool mergeFinal = finalFencePolicy(compact, queueCopyFence.load(std::memory_order_relaxed),
        deferInitial, hit && shaderHit && !measure, compactFinalFence.load(std::memory_order_relaxed));
    const bool queuedDraw = queueDrawPolicy(mergeFinal, direct, profile, measure, queueDrawCompletion.load(std::memory_order_relaxed));
    const bool deferPair = batchPending && tvScanPath && scanDestination &&
        queuedDraw && mergeFinal && useCache && useShaderCache && hit && shaderHit && !measure && !profile;
    GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, 3, 0, 1);
    if (queuedDraw) { if (verbose) (tvScanPath ? queuedDrawTV : queuedDrawDRC).fetch_add(1, std::memory_order_relaxed); }
    else if (!checkpoint(-63)) return true;
    GX2Invalidate(GX2_INVALIDATE_MODE_TEXTURE | GX2_INVALIDATE_MODE_COLOR_BUFFER,
                  output.surface.image, output.surface.imageSize);
    // Experimental: coalesce GPU-side invalidate completion into the next
    // scan-copy completion fence, only on the already proven compact path.
    // The draw has completed (-63); the copy (-79) and restore (-57) still wait.
    // Enabled by default after the reported 0.9.32 hardware tests; user can opt out.
    if (compact && queueCopyFence.load(std::memory_order_relaxed)) {
        if (verbose) (tvScanPath ? queueSkipsTV : queueSkipsDRC).fetch_add(1, std::memory_order_relaxed);
    } else if (!checkpoint(-64)) return true;
    const auto drawnAt = mark();
    auto restoreGameContext = [&]() {
        real_GX2SetContextState(gameContext);
        observedContext = gameContext; observedThread = currentThread;
        return deferPair || checkpoint(-57);
    };
    if (!lateRestore && !restoreGameContext()) return true;
    if (scanDestination) {
        // The original TV copy has already selected and marked this back buffer.
        // Replace only its pixels, never change the scan allocation or flip indices.
        GX2CopySurface(&output.surface, 0, 0, &scanDestination->surface, 0, 0);
        // The copy is queued ahead of the context restore. Keep draw completion,
        // and the mandatory post-restore fence before any scratch reuse/free.
        if (mergeFinal) { if (verbose) (tvScanPath ? finalSkipsTV : finalSkipsDRC).fetch_add(1, std::memory_order_relaxed); }
        else if (!checkpoint(-79)) return true;
        if (measure) {
            GX2CopySurface(&scanDestination->surface, 0, 0, &input.surface, 0, 0);
            if (!checkpoint(-80)) return true;
            tvAfter.store(sampleChroma(input.surface));
        }
    } else {
        scanCopy(&output, target);
        if (!checkpoint(-53)) return true;
    }
    // Finish all TV copy/readback commands under the private context before
    // restoring the game's state. Keep all copy, draw and restore fences.
    if (lateRestore) {
        if (!restoreGameContext()) return true;
    }
    // Pair mode leaves TV cache entries NOT READY and owns them until the
    // subsequent DRC completion or an explicit fallback fence. No frees here.
    if (deferPair) { *batchPending = true; return true; }
    // The final fence completed: only the plugin-owned, unused input can be freed.
    // Hysteresis prevents churn on alternating direct/fallback surfaces.
    if (useCache && retireStaging(surfaceCache, direct && !measure && !profile && leanScratchInput.load(std::memory_order_relaxed)))
        (tvScanPath ? stagingReleaseTV : stagingReleaseDRC).fetch_add(1, std::memory_order_relaxed);
    releaseShaders(true); releaseSurfaces(true);
    if (profile && tvScanPath) {
        const auto finishedAt = mark();
        stageCopy.store(msBetween(now, copiedAt));
        stageSetup.store(msBetween(copiedAt, setupAt));
        stageDraw.store(msBetween(setupAt, drawnAt));
        stagePresent.store(msBetween(drawnAt, finishedAt));
    } else if (profile && drcScanPath) {
        const auto finishedAt = mark();
        drcStageCopy.store(msBetween(now, copiedAt));
        drcStageSetup.store(msBetween(copiedAt, setupAt));
        drcStageDraw.store(msBetween(setupAt, drawnAt));
        drcStagePresent.store(msBetween(drawnAt, finishedAt));
    }
    if (verbose && direct && tvScanPath) directTVFrames.fetch_add(1, std::memory_order_relaxed);
    if (verbose && direct && drcScanPath) drcDirectFrames.fetch_add(1, std::memory_order_relaxed);
    if (verbose && fused && (tvScanPath || drcScanPath)) (tvScanPath ? fusedTV : fusedDRC).fetch_add(1, std::memory_order_relaxed);
    if (verbose && fastKind && (tvScanPath || drcScanPath)) (tvScanPath ? fastLevelsTV : fastLevelsDRC).fetch_add(1, std::memory_order_relaxed);
    if (verbose && textureHit && (tvScanPath || drcScanPath)) (tvScanPath ? textureHitsTV : textureHitsDRC).fetch_add(1, std::memory_order_relaxed);
    const uint32_t previousDone = ch.done.fetch_add(1, std::memory_order_relaxed);
    const auto finishTick = OSGetSystemTime();
    const auto passTicks = finishTick - now;
    auto elapsed = static_cast<uint32_t>(OSTicksToMilliseconds(passTicks));
    // Sample one completed pass in 64; reuse the existing end timestamp.
    // Wall time includes waits/CPU submission, not an isolated GPU timestamp.
    if (diagnosticsEnabled.load(std::memory_order_relaxed) && (previousDone & 63u) == 63u && elapsed <= 180 && (tvScanPath || drcScanPath)) {
        auto &sample = tvScanPath ? samplePassTV : samplePassDRC;
        const uint32_t us = static_cast<uint32_t>(OSTicksToMicroseconds(passTicks));
        const uint32_t old = sample.load(std::memory_order_relaxed);
        sample.store(old ? (7u*old+us+4u)/8u : us, std::memory_order_relaxed);
    }
    if (diagnosticsEnabled.load(std::memory_order_relaxed) || elapsed > 180) ch.ms.store(elapsed, std::memory_order_relaxed);
    if (ch.status.load(std::memory_order_relaxed) != 1) ch.status.store(1, std::memory_order_relaxed);
    if (elapsed > 180) stopColor(ch, 3);
    if (completed) *completed = true; // final fence and cache lifetime handling completed
    return true;
}
// Observe the game's original TV submission; do not defer it or suppress it.
// Only use the current back buffer after a normal single-target copy on this
// same graphics thread and before the original swap. DRC path is unchanged.
static uint32_t tvCopies = 0;
static OSThread *tvCopyThread = nullptr;
static bool tvCopySafe = false;
static constexpr DiscardedCounter tvObserved{0};
// Bit masks identify why an intended filter did not run. Zero is success
// or an output not requested. Trace records only requested outputs.
enum Drop : uint32_t {
    DropGate=0x001, DropForeground=0x002, DropCopy=0x004, DropUnsafe=0x008,
    DropContext=0x010, DropThread=0x020, DropSurface=0x040, DropWarmup=0x080,
    DropDisarmed=0x100, DropProcessing=0x200, DropFault=0x400, DropLegacy=0x800
};
static std::atomic<uint32_t> dropTVFrames{0}, dropDRCFrames{0};
static void recordDrop(uint32_t t, uint32_t d) {
    if (!diagnosticsEnabled.load(std::memory_order_relaxed) || menuActive.load()) return;
    if (t) dropTVFrames.fetch_add(1, std::memory_order_relaxed);
    if (d) dropDRCFrames.fetch_add(1, std::memory_order_relaxed);
}
static void resetDropTrace() { dropTVFrames.store(0); dropDRCFrames.store(0); }
static uint32_t contextDrop(int error) { return error == -72 ? DropContext : DropThread; }
static uint32_t tryTVAtSwap(bool *completed = nullptr, bool *batchPending = nullptr, const GX2ColorBuffer *snapshot = nullptr) {
    if (completed) *completed = false;
    auto &ch = tvColor;
    if (!ch.enabled.load() || neutral(ch)) return 0;
    if (gpuFault.load()) return DropFault;
    if (!ch.armed.load()) return DropDisarmed;
    if (!tvCopies) { resetTVWarmupStreak(); tvMissingTitle.fetch_add(1, std::memory_order_relaxed); ch.status.store(-81); return DropCopy; }
    if (!tvCopySafe || tvCopyContended.load() || tvCopyThread != OSGetCurrentThread() ||
        GX2GetDisplayListWriteStatus()) {
        // An unusual submission is not a GPU fault. Skip this frame, keep
        // preferences armed, and retry only a later fully validated frame.
        resetTVWarmupStreak(); tvUnsafeCopies.fetch_add(1, std::memory_order_relaxed); ch.status.store(-82); return DropUnsafe; }
    if (const int error = contextError()) { resetTVWarmupStreak(); tvContextTitle.fetch_add(1, std::memory_order_relaxed); if (knownNullBinding()) nullMissTV.fetch_add(1, std::memory_order_relaxed); ch.status.store(error); return contextDrop(error); }
    GX2ColorBuffer scan{};
    if (snapshot) { scan = *snapshot; if (diagnosticsEnabled.load(std::memory_order_relaxed)) scanQuerySaves.fetch_add(1, std::memory_order_relaxed); }
    else GX2GetCurrentScanBuffer(GX2_SCAN_TARGET_TV, &scan);
    if (detailedTiming.load()) tvTile.store(scan.surface.tileMode);
    if (!validScan(scan)) {
        resetTVWarmupStreak(); tvUnsupported.fetch_add(1, std::memory_order_relaxed); ch.status.store(-83); return DropSurface;
    }
    if (tvStartupGuard.load() && !tvStartupReady) {
        if (tvWarmupStreak < outputWarmup(fastOutputWarmup.load(), rapidStartActive(), tvWarmupFrames)) {
            ++tvWarmupStreak; tvWarmupSkipped.fetch_add(1, std::memory_order_relaxed); return DropWarmup;
        }
        tvStartupReady = true;
    }
    bool passed = false;
    filteredCopy(ch, &scan, GX2_SCAN_TARGET_TV, nullptr, &scan, &passed, batchPending);
    if (batchPending && *batchPending) return 0;
    if (passed) {
        if (!leanTelemetry.load(std::memory_order_relaxed) || detailedTiming.load(std::memory_order_relaxed))
            tvPassed.fetch_add(1, std::memory_order_relaxed);
        if (completed) *completed = true;
        return 0;
    }
    return gpuFault.load() ? DropFault : DropProcessing;
}
static uint32_t tryDRCAtSwap(bool *completed = nullptr) {
    if (completed) *completed = false;
    auto &ch = drcColor;
    if (!ch.enabled.load() || neutral(ch)) return 0;
    if (gpuFault.load()) return DropFault;
    if (!ch.armed.load()) return DropDisarmed;
    if (!drcAtSwap.load()) return 0; // legacy DRC is outside swap coverage
    if (!drcCopies) { drcWarmupStreak = 0; drcMissingTitle.fetch_add(1, std::memory_order_relaxed); ch.status.store(-81); return DropCopy; }
    if (!drcCopySafe || drcCopyContended.load() || drcCopyThread != OSGetCurrentThread() ||
        GX2GetDisplayListWriteStatus()) { drcWarmupStreak = 0; drcUnsafeCopies.fetch_add(1, std::memory_order_relaxed); ch.status.store(-82); return DropUnsafe; }
    if (const int error = contextError()) { drcWarmupStreak = 0; drcContextTitle.fetch_add(1, std::memory_order_relaxed); if (knownNullBinding()) nullMissDRC.fetch_add(1, std::memory_order_relaxed); ch.status.store(error); return contextDrop(error); }
    GX2ColorBuffer scan{};
    GX2GetCurrentScanBuffer(GX2_SCAN_TARGET_DRC, &scan);
    if (detailedTiming.load()) {
        ch.width.store(scan.surface.width); ch.height.store(scan.surface.height);
        ch.format.store(scan.surface.format); drcTile.store(scan.surface.tileMode);
        drcUse.store(static_cast<uint32_t>(scan.surface.use));
    }
    if (!validScan(scan)) {
        drcWarmupStreak = 0; drcUnsupported.fetch_add(1, std::memory_order_relaxed); ch.status.store(-83); return DropSurface;
    }
    if (drcStartupGuard.load() && !drcStartupReady) {
        if (drcWarmupStreak < outputWarmup(fastOutputWarmup.load(), rapidStartActive(), drcWarmupFrames)) {
            ++drcWarmupStreak;
            return DropWarmup;
        }
        drcStartupReady = true;
    }
    bool passed = false;
    filteredCopy(ch, &scan, GX2_SCAN_TARGET_DRC, nullptr, &scan, &passed);
    if (passed) {
        if (!leanTelemetry.load(std::memory_order_relaxed) || detailedTiming.load(std::memory_order_relaxed))
            drcPassed.fetch_add(1, std::memory_order_relaxed);
        if (completed) *completed = true;
        return 0;
    }
    return gpuFault.load() ? DropFault : DropProcessing;
}
static bool tvPreCovered() {
    return tvPreCopy && onGraphicsCore() && !GX2GetDisplayListWriteStatus() && coveredCopy(tvPreCopy, tvCopies, tvCopySafe, tvCopyContended.load(), tvCopyThread == OSGetCurrentThread());
}
static bool drcPreCovered() {
    return drcPreCopy && onGraphicsCore() && !GX2GetDisplayListWriteStatus() && coveredCopy(drcPreCopy, drcCopies, drcCopySafe, drcCopyContended.load(), drcCopyThread == OSGetCurrentThread());
}
// Only on the graphics core, with colorBusy held. Clear stale copy evidence
// before recording any new copy. Do not retain pre-release pointers.
static void rearmForegroundLocked() {
    if (!titleForeground.load() || !foregroundRearm.exchange(false)) return;
    const bool unsafe = gpuFault.load() || menuActive.load() || !fastResumeEnabled.load() || resumeCopyHazard.load();
    const auto id = OSGetTitleID();
    const auto fallback = policyForResume(id, resumeEligible.exchange(false), unsafe,
        zeroDelayResume.load() && firstReadyFrame.load());
    const auto policy = policyForInterruptedStart(id, startupInterrupted.exchange(false), unsafe,
        quickGameStart.load(), rapidGameStart.load(), fallback);
    if (isQuickStartPolicy(policy.ms)) startupRestarts.fetch_add(1, std::memory_order_relaxed);
    titleWarmupMs.store(policy.ms); titleWarmupFrames.store(policy.frames);
    resetTitleProgress();
    if (!menuActive.load()) rearmFiltersLocked();
    else { tvColor.armed.store(false); drcColor.armed.store(false); }
    fastOutputWarmup.store(isResumePolicy(policy.ms));
    if (isResumePolicy(policy.ms)) instantFG.fetch_add(1, std::memory_order_relaxed);
    tv.pending.store(tv.enabled.load() ? tv.percent.load() : 100);
}
static void advanceTitleGate();
static constexpr bool mayOpenResumeBeforeUnbind(bool tn, bool tok, bool dn, bool dok) {
    // Keep the prior complete-output path; allow a ready TV copy to open the
    // same-title gate even before the DRC copy arrives. TV is observed only
    // after the original copy returns. Do not extend this to DRC-only partials.
    return ((tn || dn) && tok && dok) || (tn && tok);
}
static constexpr bool allRequestedReady(bool tvNeeded, bool tvOK, bool drcNeeded, bool drcOK) {
    return (tvNeeded || drcNeeded) && (!tvNeeded || tvOK) && (!drcNeeded || drcOK);
}
// Caller holds colorBusy; only the real game scan surfaces are inspected.
// A missing output, unsupported surface, foreign thread or unsafe context
// retains the original rapid/conservative gate. Never access OSScreen buffers.
static bool tryOpenValidatedStartup() {
    if (titleGateReady.load() || !firstGameFrame.load(std::memory_order_relaxed) || !rapidStartActive() ||
        !isGameTitle(OSGetTitleID()) || !titleForeground.load() ||
        foregroundRearm.load() || rearmRequested.load() || menuActive.load() || gpuFault.load() ||
        resumeCopyHazard.load() || !firstReadyFrame.load() || !onGraphicsCore() ||
        GX2GetDisplayListWriteStatus() || contextError()) return false;
    const bool tn = tvColor.enabled.load() && !neutral(tvColor);
    const bool dn = drcColor.enabled.load() && !neutral(drcColor);
    if ((tn && !tvColor.armed.load()) || (dn && (!drcColor.armed.load() || !drcAtSwap.load()))) return false;
    auto *thread = OSGetCurrentThread();
    const bool tok = tn && coveredCopy(tvCopies, tvCopies, tvCopySafe, tvCopyContended.load(), tvCopyThread == thread);
    const bool dok = dn && coveredCopy(drcCopies, drcCopies, drcCopySafe, drcCopyContended.load(), drcCopyThread == thread);
    if (!allRequestedReady(tn, tok, dn, dok)) return false;
    GX2ColorBuffer scan{};
    if (tn) { GX2GetCurrentScanBuffer(GX2_SCAN_TARGET_TV, &scan); if (!validScan(scan)) return false; }
    if (dn) { scan = {}; GX2GetCurrentScanBuffer(GX2_SCAN_TARGET_DRC, &scan); if (!validScan(scan)) return false; }
    if (contextError() || !titleForeground.load() || foregroundRearm.load() || menuActive.load() || gpuFault.load()) return false;
    titleStreak = 1; titleEligible.store(1); titleWaitMs.store(0);
    titleWarmupMs.store(0); titleWarmupFrames.store(1);
    fastOutputWarmup.store(true);
    titleGateReady.store(true); gateOpens.fetch_add(1, std::memory_order_relaxed);
    validatedStarts.fetch_add(1, std::memory_order_relaxed);
    return true;
}
static void beforeContextUnbind() {
    bool openedHere = false;
    // A same-title zero-delay resume can encounter an explicit unbind before
    // its first swap. Open only on current-epoch validated copies; never use
    // this at a cold title start, or with an outstanding rearm/menu/fault.
    if (!canFilter() && titleForeground.load() && !foregroundRearm.load() &&
        !titleGateReady.load() && titleWarmupMs.load() == zeroResumePolicy.ms &&
        fastOutputWarmup.load() && zeroDelayResume.load() && firstReadyFrame.load() &&
        !gpuFault.load() && !menuActive.load() && !rearmRequested.load() &&
        onGraphicsCore() && !GX2GetDisplayListWriteStatus() && !contextError()) {
        if (!colorBusy.test_and_set(std::memory_order_acquire)) {
            // A completed TV copy can be filtered now; an unready DRC
            // must still pass its own checks later.
            const bool tn = tvColor.armed.load() && !neutral(tvColor);
            const bool dn = drcAtSwap.load() && drcColor.armed.load() && !neutral(drcColor);
            const bool tok = !tn || coveredCopy(tvCopies, tvCopies, tvCopySafe, tvCopyContended.load(), tvCopyThread == OSGetCurrentThread());
            const bool dok = !dn || coveredCopy(drcCopies, drcCopies, drcCopySafe, drcCopyContended.load(), drcCopyThread == OSGetCurrentThread());
            if (mayOpenResumeBeforeUnbind(tn, tok, dn, dok) && !contextError() && !rearmRequested.load()) {
                advanceTitleGate();
                if (canFilter()) {
                    openedHere = true; firstReadyCount.fetch_add(1, std::memory_order_relaxed);
                    if (!(tok && dok)) partialResumeOpens.fetch_add(1, std::memory_order_relaxed);
                }
            }
            colorBusy.clear(std::memory_order_release);
        }
    }
    if (!canFilter() || gpuFault.load() || rearmRequested.load() || contextError() || GX2GetDisplayListWriteStatus()) return;
    if ((!tvColor.armed.load() || neutral(tvColor)) &&
        (!drcAtSwap.load() || !drcColor.armed.load() || neutral(drcColor))) return;
    if (colorBusy.test_and_set(std::memory_order_acquire)) return;
    if (canFilter() && !gpuFault.load() && !rearmRequested.load() && !contextError()) {
        // Never bypass startup guards, and never process a copy twice.
        if (tvColor.armed.load() && !neutral(tvColor) && (!tvStartupGuard.load() || tvStartupReady || openedHere || fastOutputWarmup.load()) &&
            coveredCopy(tvCopies, tvCopies, tvCopySafe, tvCopyContended.load(), tvCopyThread == OSGetCurrentThread()) &&
            !tvPreCovered()) {
            bool passed = false;
            if (!tryTVAtSwap(&passed) && passed) {
                tvPreCopy = tvCopies; preUnbindTV.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if (!gpuFault.load() && drcAtSwap.load() && drcColor.armed.load() && !neutral(drcColor) &&
            (!drcStartupGuard.load() || drcStartupReady || openedHere || fastOutputWarmup.load()) &&
            coveredCopy(drcCopies, drcCopies, drcCopySafe, drcCopyContended.load(), drcCopyThread == OSGetCurrentThread()) &&
            !drcPreCovered()) {
            bool passed = false;
            if (!tryDRCAtSwap(&passed) && passed) {
                drcPreCopy = drcCopies; preUnbindDRC.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
    colorBusy.clear(std::memory_order_release);
}
static constexpr bool nonoverlap(uintptr_t a, uint32_t as, uintptr_t b, uint32_t bs) {
    return a && b && as && bs && (a < b ? b - a >= as : a - b >= bs);
}
DECL_FUNCTION(void, GX2CopyColorBufferToScanBuffer, const GX2ColorBuffer *buffer, GX2ScanTarget target) {
    const uint32_t mask = static_cast<uint32_t>(target);
    const bool isTV = (mask & 3u) != 0, isDRC = (mask & 12u) != 0;
    // Preserve the tested TV ordering: original submission first, observation second.
    if (isTV) real_GX2CopyColorBufferToScanBuffer(buffer, target);
    // Observe normal submissions on the issuing thread. A mixed/foreign/alternate
    // target sequence is not safe just because its final submission was safe.
    // A foreign/alternate copy before rearm may have touched the next buffer.
    // Do not discard that evidence to take the zero-delay path.
    if ((isTV || isDRC) && foregroundRearm.load() &&
        (!onGraphicsCore() || GX2GetDisplayListWriteStatus() || !primaryMask(mask) || !buffer))
        resumeCopyHazard.store(true);
    const bool early = (isTV || isDRC) && foregroundRearm.load() && resumeEligible.load() &&
        titleForeground.load() && fastResumeEnabled.load() && zeroDelayResume.load() && firstReadyFrame.load() && !resumeCopyHazard.load() &&
        !gpuFault.load() && !menuActive.load() && !rearmRequested.load() && onGraphicsCore() &&
        !GX2GetDisplayListWriteStatus() && primaryMask(mask) && buffer;
    if (early || (isTV && tvColor.armed.load()) || (isDRC && drcColor.armed.load())) {
        if (!colorBusy.test_and_set(std::memory_order_acquire)) {
            if (early && foregroundRearm.load() && titleForeground.load() && !menuActive.load() && !resumeCopyHazard.load()) {
                rearmForegroundLocked();
                earlyRearms.fetch_add(1, std::memory_order_relaxed);
            }
            const bool safe = primaryMask(mask) && buffer &&
                static_cast<int>(OSGetCoreId()) == GX2GetMainCoreId() && !GX2GetDisplayListWriteStatus();
            auto *thread = OSGetCurrentThread();
            if (isTV && tvColor.armed.load()) {
                tvCopySafe = extendCopySafety(tvCopies, tvCopySafe, tvCopyThread == thread, safe && (mask & 1u));
                ++tvCopies; if (detailedTiming.load(std::memory_order_relaxed)) tvObserved.fetch_add(1, std::memory_order_relaxed); tvCopyThread = thread;

            }
            if (isDRC && drcColor.armed.load()) {
                drcCopySafe = extendCopySafety(drcCopies, drcCopySafe, drcCopyThread == thread, safe && (mask & 4u));
                ++drcCopies; drcCopyThread = thread;

            }
            if (canFilter() && isTV && isDRC && drcColor.armed.load() && !drcAtSwap.load()) stopColor(drcColor, -6);
            colorBusy.clear(std::memory_order_release);
        } else {
            if (foregroundRearm.load()) resumeCopyHazard.store(true);
            // Fail closed on a missed observation. Do not treat subsequent
            // copies as evidence that the earlier one was safe.
            if (isTV) tvCopyContended.store(true);
            if (isDRC) drcCopyContended.store(true);
        }
    }
    if (isTV) return;
    // Swap-path DRC has already recorded its submission above. Avoid the
    // second lock and legacy dispatch when extended profiling is disabled.
    if (isDRC && drcAtSwap.load() && !detailedTiming.load()) {
        real_GX2CopyColorBufferToScanBuffer(buffer, target);
        return;
    }
    if (isDRC && !colorBusy.test_and_set(std::memory_order_acquire)) {
        bool sent = false;
        if (buffer && detailedTiming.load()) { drcColor.width.store(buffer->surface.width); drcColor.height.store(buffer->surface.height); drcColor.format.store(buffer->surface.format); }
        if (canFilter() && !gpuFault.load() && drcColor.armed.load() && !drcAtSwap.load()) {
            if (static_cast<int>(OSGetCoreId()) == GX2GetMainCoreId()) checkRenderGapLocked(OSGetSystemTime());
            if (canFilter()) sent = filteredCopy(drcColor, buffer, target, real_GX2CopyColorBufferToScanBuffer);
        }
        colorBusy.clear(std::memory_order_release);
        if (sent) return;
    }
    real_GX2CopyColorBufferToScanBuffer(buffer, target);
}
WUPS_MUST_REPLACE_FOR_PROCESS(GX2CopyColorBufferToScanBuffer, WUPS_LOADER_LIBRARY_GX2,
                             GX2CopyColorBufferToScanBuffer, WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
// Only observe ordinary swaps during the mandatory guard. No allocations,
// scan-buffer access, GPU fences or gamma writes until the gate opens.
static void advanceTitleGate() {
    if (!titleForeground.load() || titleGateReady.load() || menuActive.load() || foregroundRearm.load()) return;
    if (isResumePolicy(titleWarmupMs.load()) && (gpuFault.load() || !fastResumeEnabled.load() ||
        (titleWarmupMs.load() == zeroResumePolicy.ms && (!zeroDelayResume.load() || !firstReadyFrame.load())))) {
        fastOutputWarmup.store(false);
        const auto policy = policyForTitle(OSGetTitleID());
        titleWarmupMs.store(policy.ms); titleWarmupFrames.store(policy.frames);
        resetTitleProgress();
    }
    if (static_cast<int>(OSGetCoreId()) != GX2GetMainCoreId()) return;
    // A shortened gate requires consecutive eligible main-core swaps. A
    // missing context/copy restarts its evidence instead of counting stale frames.
    auto rejectFastSwap = []() { if (isResumePolicy(titleWarmupMs.load()) || isQuickStartPolicy(titleWarmupMs.load())) resetTitleProgress(); };
    if (GX2GetDisplayListWriteStatus()) { rejectFastSwap(); return; }
    if (isQuickStartPolicy(titleWarmupMs.load()) && (!quickGameStart.load() || gpuFault.load() ||
        (titleWarmupMs.load() == rapidGamePolicy.ms && !rapidGameStart.load()))) {
        const auto policy = policyForTitle(OSGetTitleID());
        titleWarmupMs.store(policy.ms); titleWarmupFrames.store(policy.frames); resetTitleProgress();
    }
    const bool tvNeeded = tvColor.armed.load() && !neutral(tvColor);
    const bool drcNeeded = drcColor.armed.load() && !neutral(drcColor);
    // A disconnected or unused screen must not prevent the other screen
    // from starting. Individual output guards still check their own copies.
    if (tvNeeded || drcNeeded) {
        if (contextError()) { rejectFastSwap(); return; }
        const bool tvOK = tvNeeded && tvCopies > 0 && tvCopySafe && !tvCopyContended.load() && tvCopyThread == OSGetCurrentThread();
        const bool drcOK = drcNeeded && drcCopies > 0 && drcCopySafe && !drcCopyContended.load() && drcCopyThread == OSGetCurrentThread();
        if (!tvOK && !drcOK) { rejectFastSwap(); return; }
    }
    const OSTime now = OSGetSystemTime();
    if (!titleStableSince || !titleLastEligible || OSTicksToMilliseconds(now - titleLastEligible) > titleMaxGapMs)
        resetTitleProgress();
    if (!titleStableSince) titleStableSince = now;
    titleLastEligible = now;
    if (titleStreak < titleWarmupFrames.load()) ++titleStreak;
    const auto elapsed = static_cast<uint32_t>(OSTicksToMilliseconds(now - titleStableSince));
    titleWaitMs.store(elapsed); titleEligible.store(titleStreak);
    if (titleStreak >= titleWarmupFrames.load() && elapsed >= titleWarmupMs.load()) {
        titleGateReady.store(true); gateOpens.fetch_add(1, std::memory_order_relaxed);
    }
}
static void applyPendingTVGamma(bool gammaSafe, bool before) {
    if (gammaSafe && tv.pending.load(std::memory_order_acquire) && canFilter() && !gpuFault.load() &&
        !busy.test_and_set(std::memory_order_acquire)) {
        const int32_t t = tv.pending.exchange(0, std::memory_order_acq_rel);
        if (t) {
            applyRequest(tv, t);
            if (before) gammaPreWrites.fetch_add(1, std::memory_order_relaxed);
        }
        busy.clear(std::memory_order_release);
    }
}
// Only called with the render lock held, after the DRC attempt and before
// any cache cleanup, rearm or real swap. TV's two caches are still not ready.
static bool finishPairedTV(bool pairDRCDone, OSTime pairStart, bool dualTrace) {
    // DRC's successful final fence also completes earlier TV commands.
    // If DRC skipped/failed before submission, explicitly fence TV.
    // On GPU fault never mark the TV allocations ready or release them.
    if (!gpuFault.load() && (pairDRCDone || GX2DrawDone())) {
        // A pending pair is only produced by queuedDraw on the direct path;
        // the successful final fence above has completed both resource uses.
        retireStaging(tvScratch, leanScratchInput.load(std::memory_order_relaxed));
        tvScratch.ready = true; tvShaders.ready = true;
        if (tvColor.status.load(std::memory_order_relaxed) != 1) tvColor.status.store(1, std::memory_order_relaxed);
        const uint32_t prev = tvColor.done.fetch_add(1, std::memory_order_relaxed);
        const auto ticks = OSGetSystemTime() - pairStart;
        const auto ms = static_cast<uint32_t>(OSTicksToMilliseconds(ticks));
        if (diagnosticsEnabled.load(std::memory_order_relaxed) || ms > 180) tvColor.ms.store(ms, std::memory_order_relaxed);
        if (ms > 180) stopColor(tvColor, 3);
        if (diagnosticsEnabled.load(std::memory_order_relaxed)) {
            if (pairDRCDone) pairedFrames.fetch_add(1, std::memory_order_relaxed);
            else pairedFallbacks.fetch_add(1, std::memory_order_relaxed);
        }
        if (diagnosticsEnabled.load(std::memory_order_relaxed) && pairDRCDone && (prev & 63u) == 63u && ms <= 180) {
            const uint32_t us = static_cast<uint32_t>(OSTicksToMicroseconds(ticks));
            const uint32_t old = pairedSampleUs.load(std::memory_order_relaxed);
            pairedSampleUs.store(old ? (7u*old+us+4u)/8u : us, std::memory_order_relaxed);
        }
        if (dualTrace) tvPassed.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    if (!gpuFault.load()) rememberGPUFault(tvColor, -90);
    failGPU(tvColor); return false;
}
DECL_FUNCTION(void, GX2SwapScanBuffers) {
    // Foreground callbacks only signal; perform state rearming on the render thread.
    bool gammaSafe = false;
    if (!colorBusy.test_and_set(std::memory_order_acquire)) {
        if (titleForeground.load() && static_cast<int>(OSGetCoreId()) == GX2GetMainCoreId() && !GX2GetDisplayListWriteStatus()) {
            const OSTime now = OSGetSystemTime();
            checkRenderGapLocked(now);
            lastMainSwap = now;
        }
        if (onGraphicsCore() && !GX2GetDisplayListWriteStatus()) rearmForegroundLocked();
        const bool wasReady = canFilter();
        if (!wasReady && !tryOpenValidatedStartup()) advanceTitleGate();
        const bool readyNow = canFilter();
        const bool openingFast = mayFilterOpeningFrame(wasReady, readyNow,
            (fastOutputWarmup.load() && isResumePolicy(titleWarmupMs.load())) || rapidStartActive(),
            firstReadyFrame.load(), !gpuFault.load() && !rearmRequested.load());
        if (openingFast) {
            if (rapidStartActive()) rapidOpeningFrames.fetch_add(1, std::memory_order_relaxed);
            else firstReadyCount.fetch_add(1, std::memory_order_relaxed);
        }
        if ((!wasReady && !openingFast) || !readyNow) {
            if ((!leanTelemetry.load(std::memory_order_relaxed) || detailedTiming.load(std::memory_order_relaxed)) &&
                (tvColor.enabled.load() || drcColor.enabled.load())) gatedSwaps.fetch_add(1, std::memory_order_relaxed);
            const uint32_t reason = titleForeground.load() ? DropGate : DropForeground;
            recordDrop(tvColor.enabled.load() && !neutral(tvColor) ? reason : 0u,
                       drcAtSwap.load() && drcColor.enabled.load() && !neutral(drcColor) ? reason : 0u);
            // Cold startup and conservative resume still pass the opening frame unchanged.
            tvCopies = 0; tvCopyThread = nullptr; tvCopySafe = false; tvCopyContended.store(false);
            drcCopies = 0; drcCopyThread = nullptr; drcCopySafe = false; drcCopyContended.store(false);
            tvPreCopy = 0; drcPreCopy = 0;
            if (titleForeground.load() && !menuActive.load() && rearmRequested.exchange(false)) rearmFiltersLocked();
            colorBusy.clear(std::memory_order_release);
            real_GX2SwapScanBuffers();
            return;
        }
        gammaSafe = static_cast<int>(OSGetCoreId()) == GX2GetMainCoreId() && !GX2GetDisplayListWriteStatus();
        const bool dualTrace = !leanTelemetry.load(std::memory_order_relaxed) || detailedTiming.load(std::memory_order_relaxed);
        const bool dualRequested = dualTrace && tvColor.armed.load() && !gpuFault.load() &&
            !neutral(tvColor) && drcAtSwap.load() && drcColor.armed.load() && !neutral(drcColor);
        const uint32_t previous = dualRequested ? tvColor.done.load() : 0;
        const bool tvAlreadyPresented = tvPreCovered();
        bool pairPending = false, pairDRCDone = false, pairCandidate = false;
        OSTime pairStart = 0;
        GX2ColorBuffer ts{}, ds{};
        if (pairedOutputFence.load(std::memory_order_relaxed) && !detailedTiming.load() &&
            !tvAlreadyPresented && !drcPreCovered() && tvStartupReady && drcStartupReady &&
            tvColor.armed.load() && !neutral(tvColor) && drcAtSwap.load() && drcColor.armed.load() && !neutral(drcColor) &&
            tvScratch.ready && drcScratch.ready && tvShaders.ready && drcShaders.ready &&
            !gpuFault.load() && !rearmRequested.load() && !contextError() && !GX2GetDisplayListWriteStatus() &&
            coveredCopy(tvCopies, tvCopies, tvCopySafe, tvCopyContended.load(), tvCopyThread == OSGetCurrentThread()) &&
            coveredCopy(drcCopies, drcCopies, drcCopySafe, drcCopyContended.load(), drcCopyThread == OSGetCurrentThread())) {
            GX2GetCurrentScanBuffer(GX2_SCAN_TARGET_TV, &ts); GX2GetCurrentScanBuffer(GX2_SCAN_TARGET_DRC, &ds);
            pairCandidate = validScan(ts) && validScan(ds) &&
                nonoverlap(reinterpret_cast<uintptr_t>(ts.surface.image), ts.surface.imageSize,
                           reinterpret_cast<uintptr_t>(ds.surface.image), ds.surface.imageSize);
            if (pairCandidate) pairStart = OSGetSystemTime();
        }
        uint32_t tvDrop = tvAlreadyPresented ? 0u : (pairCandidate ? tryTVAtSwap(nullptr, &pairPending, &ts) : tryTVAtSwap());
        // Pre-unbind processing already incremented Pass.
        const uint32_t drcPrevious = dualRequested ? drcColor.done.load() : 0;
        const bool drcAlreadyPresented = drcPreCovered();
        const uint32_t drcDrop = drcAlreadyPresented ? 0u : (pairPending ? tryDRCAtSwap(&pairDRCDone) : tryDRCAtSwap());
        if (pairPending && !finishPairedTV(pairDRCDone, pairStart, dualTrace)) tvDrop = DropFault;
        recordDrop(tvDrop, drcDrop);
        // Observe dual-screen success without changing either GPU path. Exclude startup guard frames.
        if (dualRequested && (!tvStartupGuard.load() || tvStartupReady) &&
            (!drcStartupGuard.load() || drcStartupReady)) {
            dualAttempts.fetch_add(1, std::memory_order_relaxed);
            if ((tvAlreadyPresented || tvColor.done.load() != previous) &&
                (drcAlreadyPresented || drcColor.done.load() != drcPrevious))
                dualCompleted.fetch_add(1, std::memory_order_relaxed);
        }
        // Cache cleanup is rare. Check whether any release is actually requested
        // before querying core, thread and display-list state. Preserve all free guards.
        const bool tvNeutral = neutral(tvColor);
        const bool drcNeutral = neutral(drcColor);
        const bool freeTVBuf = tvScratch.ready && (!reuseTVBuffers.load() || !tvColor.armed.load() || tvNeutral);
        const bool freeTVSh = tvShaders.ready && (!reuseTVShaders.load() || !tvColor.armed.load() || tvNeutral);
        const bool freeDRCBuf = drcScratch.ready && (!reuseDRCBuffers.load() || !drcAtSwap.load() || !drcColor.armed.load() || drcNeutral);
        const bool freeDRCSh = drcShaders.ready && (!reuseDRCShaders.load() || !drcAtSwap.load() || !drcColor.armed.load() || drcNeutral);
        if ((freeTVBuf || freeTVSh || freeDRCBuf || freeDRCSh) && !gpuFault.load() &&
            onGraphicsCore() && !GX2GetDisplayListWriteStatus()) {
            auto *const thread = OSGetCurrentThread();
            if (freeTVBuf && tvScratch.owner == thread) freeScratch(tvScratch);
            if (freeTVSh && tvShaders.owner == thread) freeShaderCache(tvShaders);
            if (freeDRCBuf && drcScratch.owner == thread) freeScratch(drcScratch);
            if (freeDRCSh && drcShaders.owner == thread) freeShaderCache(drcShaders);
        }
        tvCopies = 0; tvCopyThread = nullptr; tvCopySafe = false; tvCopyContended.store(false);
        drcCopies = 0; drcCopyThread = nullptr; drcCopySafe = false; drcCopyContended.store(false);
        tvPreCopy = 0; drcPreCopy = 0;
        if (rearmRequested.exchange(false)) rearmFiltersLocked();
        colorBusy.clear(std::memory_order_release);
    } else {
        invalidateContext();
        tvCopyContended.store(true); drcCopyContended.store(true);
        
    }
    // GPU work and context restoration already completed; apply hardware gamma
    // before submitting the presentation if opted in. Fallback preserves old order.
    if (gammaBeforeSwap.load(std::memory_order_relaxed)) applyPendingTVGamma(gammaSafe, true);
    real_GX2SwapScanBuffers();
    applyPendingTVGamma(gammaSafe, false);
}
WUPS_MUST_REPLACE_FOR_PROCESS(GX2SwapScanBuffers, WUPS_LOADER_LIBRARY_GX2,
                             GX2SwapScanBuffers, WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);

// Persist only user-facing choices and the reversible preset snapshot.
// The storage namespace and the ten old color keys intentionally do not change.
static constexpr const char *tvKeys[] = {"tvSat","tvCon","tvGamma","tvBrightness","tvBlack"};
static constexpr const char *drcKeys[] = {"drcSat","drcCon","drcShaderGamma","drcBrightness","drcBlack"};
static constexpr const char *previousKeys[] = {"presetPreviousSat","presetPreviousCon","presetPreviousGamma","presetPreviousBrightness","presetPreviousBlack"};
static void recordStorageError(int32_t &first, WUPSStorageError result) {
    if (!first && result != WUPS_STORAGE_ERROR_SUCCESS) first = static_cast<int32_t>(result);
}
static void commitSettings() {
    // While the config menu is open no filter is armed. Publish the entire
    // configuration before menuClosed permits any further GPU work.
    settings.normalize();
    tvColor.saturation.store(settings.tvColors[0]); tvColor.contrast.store(settings.tvColors[1]);
    tv.percent.store(settings.tvColors[2]); tvColor.brightness.store(settings.tvColors[3]); tvColor.black.store(settings.tvColors[4]);
    drcColor.saturation.store(settings.drcColors[0]); drcColor.contrast.store(settings.drcColors[1]);
    drcShaderGamma.store(settings.drcColors[2]); drcColor.brightness.store(settings.drcColors[3]); drcColor.black.store(settings.drcColors[4]);
    tvColor.enabled.store(settings.effectiveTV()); drcColor.enabled.store(settings.effectiveDRC());
    const bool old = diagnosticsEnabled.exchange(settings.diagnostics);
    if (old != settings.diagnostics) {
        pairedFrames.store(0); pairedFallbacks.store(0); pairedSampleUs.store(0);
        scanQuerySaves.store(0); samplePassTV.store(0); samplePassDRC.store(0); resetDropTrace();
    }
}
static void loadPreferences() {
    int32_t error=0;
    auto loadBool = [&](const char *key, bool &value, bool initial) {
        value=initial;
        auto r=WUPSStorageAPI::GetOrStoreDefault(key,value,initial);
        recordStorageError(error,r);
        if (r != WUPS_STORAGE_ERROR_SUCCESS) value=initial;
        return r == WUPS_STORAGE_ERROR_SUCCESS;
    };
    auto loadInt = [&](const char *key, int32_t &value) {
        value=100;
        auto r=WUPSStorageAPI::GetOrStoreDefault(key,value,int32_t{100});
        recordStorageError(error,r);
        if (r != WUPS_STORAGE_ERROR_SUCCESS) value=100;
        return r == WUPS_STORAGE_ERROR_SUCCESS;
    };
    settings=screenfilter::Settings{};
    // Existing pre-master-switch configurations retain their old behavior.
    bool legacyTV=false, legacyDRC=false;
    const bool hadTV=WUPSStorageAPI::Get("tvColor",legacyTV)==WUPS_STORAGE_ERROR_SUCCESS;
    const bool hadDRC=WUPSStorageAPI::Get("drcColor",legacyDRC)==WUPS_STORAGE_ERROR_SUCCESS;
    loadBool("enablePlugin",settings.enabled,hadTV || hadDRC);
    loadBool("tvColor",settings.tv,false); loadBool("drcColor",settings.drc,false);
    loadBool("diagnostics",settings.diagnostics,false);
    bool legacyPreset=false;
    loadBool("enhancedGamePad",legacyPreset,false);
    // Legacy 0.99 active preset maps to preset 1. Save both keys for migration.
    auto presetResult=WUPSStorageAPI::GetOrStoreDefault("enhancedPresetId",settings.activePreset,int32_t{legacyPreset?1:0});
    recordStorageError(error,presetResult);
    if (presetResult!=WUPS_STORAGE_ERROR_SUCCESS ||
        (settings.activePreset!=0 && !screenfilter::validPreset(settings.activePreset))) settings.activePreset=0;
    for (unsigned i=0;i<5;++i) {
        loadInt(tvKeys[i],settings.tvColors[i]); loadInt(drcKeys[i],settings.drcColors[i]);
    }
    // Missing or malformed backup keys must never be treated as a valid
    // personal snapshot. A legacy JSON simply has no active preset.
    if (screenfilter::validPreset(settings.activePreset)) {
        auto r=WUPSStorageAPI::Get("presetPreviousDRC",settings.previousDRC);
        bool backupOK=r==WUPS_STORAGE_ERROR_SUCCESS; recordStorageError(error,r);
        for (unsigned i=0;i<5;++i) {
            r=WUPSStorageAPI::Get(previousKeys[i],settings.previous[i]);
            recordStorageError(error,r); backupOK=backupOK && r==WUPS_STORAGE_ERROR_SUCCESS;
        }
        if (!backupOK) settings.activePreset=0;
    }
    // On a storage failure retain valid color entries, but fail closed for GPU work.
    if (error) settings.enabled=false;
    settings.normalize(); commitSettings(); storageLoadStatus.store(error);
}
static void savePreferences() {
    int32_t error=0;
    auto save=[&](const char *key, auto value) { recordStorageError(error,WUPSStorageAPI::Store(key,value)); };
    save("enablePlugin",settings.enabled); save("tvColor",settings.tv); save("drcColor",settings.drc);
    save("diagnostics",settings.diagnostics); save("enhancedGamePad",screenfilter::validPreset(settings.activePreset)); save("enhancedPresetId",settings.activePreset); save("presetPreviousDRC",settings.previousDRC);
    for (unsigned i=0;i<5;++i) {
        save(tvKeys[i],settings.tvColors[i]); save(drcKeys[i],settings.drcColors[i]); save(previousKeys[i],settings.previous[i]);
    }
    if (!error) recordStorageError(error,WUPSStorageAPI::SaveStorage());
    storageSaveStatus.store(error);
}
// All items read the same editing model on demand. No stale per-row copies,
// no custom controller hook, no GPU calls from WUPS callbacks.
enum class MenuKind { Toggle, Range, Preset, Reset, Snapshot };
struct MenuRow {
    const char *name;
    MenuKind kind;
    bool *toggle=nullptr;
    int32_t *value=nullptr;
    int32_t minimum=0, maximum=0;
    const char *snapshot=nullptr;
    unsigned heldFrames=0;
    uint32_t heldDirection=0;
    int32_t presetId=0;
};
static char diagState[80], diagStorage[80], diagFault[80], diagJoint[80], diagTimes[80], diagDrops[80];
static MenuRow menuRows[] = {
    {"Enable plugin",MenuKind::Toggle,&settings.enabled},
    {"TV Color",MenuKind::Toggle,&settings.tv},
    {"Saturation (%)",MenuKind::Range,nullptr,&settings.tvColors[0],0,150},
    {"Contrast (%)",MenuKind::Range,nullptr,&settings.tvColors[1],80,130},
    {"Gamma (%)",MenuKind::Range,nullptr,&settings.tvColors[2],80,130},
    {"Brightness (%)",MenuKind::Range,nullptr,&settings.tvColors[3],50,150},
    {"Black level (%)",MenuKind::Range,nullptr,&settings.tvColors[4],80,120},
    {"GamePad Color",MenuKind::Toggle,&settings.drc},
    {"Enhanced GamePad - Preset 1",MenuKind::Preset,nullptr,nullptr,0,0,nullptr,0,0,1},
    {"Enhanced GamePad - Preset 2",MenuKind::Preset,nullptr,nullptr,0,0,nullptr,0,0,2},
    {"Enhanced GamePad - Preset 3",MenuKind::Preset,nullptr,nullptr,0,0,nullptr,0,0,3},
    {"Enhanced GamePad - Preset 4",MenuKind::Preset,nullptr,nullptr,0,0,nullptr,0,0,4},
    {"Saturation (%)",MenuKind::Range,nullptr,&settings.drcColors[0],0,150},
    {"Contrast (%)",MenuKind::Range,nullptr,&settings.drcColors[1],80,130},
    {"Gamma (%)",MenuKind::Range,nullptr,&settings.drcColors[2],50,150},
    {"Brightness (%)",MenuKind::Range,nullptr,&settings.drcColors[3],50,150},
    {"Black level (%)",MenuKind::Range,nullptr,&settings.drcColors[4],80,120},
    {"Reset color settings",MenuKind::Reset},
    {"Diagnostics",MenuKind::Toggle,&settings.diagnostics},
    {"Filter status",MenuKind::Snapshot,nullptr,nullptr,0,0,diagState},
    {"Storage",MenuKind::Snapshot,nullptr,nullptr,0,0,diagStorage},
    {"GPU faults",MenuKind::Snapshot,nullptr,nullptr,0,0,diagFault},
    {"Joint / fallback / saved queries",MenuKind::Snapshot,nullptr,nullptr,0,0,diagJoint},
    {"Processing time (us)",MenuKind::Snapshot,nullptr,nullptr,0,0,diagTimes},
    {"Missed passes TV / GamePad",MenuKind::Snapshot,nullptr,nullptr,0,0,diagDrops},
};
static bool diagnosticRowsPresent=false;
static int32_t renderRow(void *context,char *out,int32_t size,bool selected) {
    if (!context || !out || size<=0) return -1;
    const auto &r=*static_cast<MenuRow *>(context);
    switch (r.kind) {
        case MenuKind::Toggle:
            if (r.toggle==&settings.diagnostics && selected && *r.toggle && !diagnosticRowsPresent)
                std::snprintf(out,size,"True (reopen for data)");
            else std::snprintf(out,size,"%s",*r.toggle?"True":"False");
            break;
        case MenuKind::Range: std::snprintf(out,size,selected?"< %d%% > (\xEE\x80\x82 Reset)":"%d%%",*r.value); break;
        case MenuKind::Preset:
            // The same UTF-8 radio glyphs are used by StyleMiiU's Aroma menu.
            std::snprintf(out,size,"%s%s",settings.activePreset==r.presetId?"\xE2\x97\x89":"\xE2\x97\x8B",selected?(settings.activePreset==r.presetId?" \xEE\x80\x80/\xEE\x80\x82 Restore":" \xEE\x80\x80 Apply"):""); break;
        case MenuKind::Reset: std::snprintf(out,size,"%s",selected?"\xEE\x80\x80 Reset":""); break;
        case MenuKind::Snapshot: std::snprintf(out,size,"%s",settings.diagnostics?r.snapshot:"Off"); break;
    }
    return 0;
}
static int32_t rowDisplay(void *c,char *out,int32_t size) { return renderRow(c,out,size,false); }
static int32_t rowSelectedDisplay(void *c,char *out,int32_t size) { return renderRow(c,out,size,true); }
static void rowRestore(void *context) {
    auto &r=*static_cast<MenuRow *>(context);
    if (r.kind==MenuKind::Range) *r.value=100;
    else if (r.kind==MenuKind::Preset && settings.activePreset==r.presetId) settings.restorePreset();
    else if (r.kind==MenuKind::Toggle) *r.toggle=false;
}
static void rowInput(void *context,WUPSConfigSimplePadData input) {
    auto &r=*static_cast<MenuRow *>(context);
    const auto buttons=static_cast<uint32_t>(input.buttons_d);
    if (buttons & WUPS_CONFIG_BUTTON_X) { rowRestore(context); return; }
    const bool left=buttons & WUPS_CONFIG_BUTTON_LEFT, right=buttons & WUPS_CONFIG_BUTTON_RIGHT, a=buttons & WUPS_CONFIG_BUTTON_A;
    switch (r.kind) {
        case MenuKind::Range: {
            const uint32_t direction=static_cast<uint32_t>(input.buttons_h) & (WUPS_CONFIG_BUTTON_LEFT|WUPS_CONFIG_BUTTON_RIGHT);
            if (direction!=r.heldDirection) { r.heldDirection=direction; r.heldFrames=0; }
            else if (direction && r.heldFrames<60000) ++r.heldFrames;
            const bool repeat=r.heldFrames>=20 && (r.heldFrames-20)%3==0;
            const bool l=buttons & WUPS_CONFIG_BUTTON_L, rr=buttons & WUPS_CONFIG_BUTTON_R;
            if (l || rr) {
                if (l!=rr) *r.value=std::clamp(*r.value+(rr?20:-20),r.minimum,r.maximum);
            } else if (left!=right) *r.value=std::clamp(*r.value+(right?1:-1),r.minimum,r.maximum);
            else if (!left && !right && repeat && (direction==WUPS_CONFIG_BUTTON_LEFT || direction==WUPS_CONFIG_BUTTON_RIGHT))
                *r.value=std::clamp(*r.value+(direction==WUPS_CONFIG_BUTTON_RIGHT?1:-1),r.minimum,r.maximum);
            break;
        }
        case MenuKind::Toggle:
            if (left!=right) *r.toggle=right;
            else if (a) *r.toggle=!*r.toggle;
            break;
        case MenuKind::Preset: if (a) settings.togglePreset(r.presetId); break;
        case MenuKind::Reset: if (a) settings.resetColors(); break;
        case MenuKind::Snapshot: break;
    }
}
static void rowSelected(void *context,bool) { auto &r=*static_cast<MenuRow *>(context); r.heldFrames=0; r.heldDirection=0; }
static bool rowMovement(void *) { return true; }
static void rowNoop(void *) {}
static bool addRow(WUPSConfigCategoryHandle root,MenuRow &r) {
    WUPSConfigAPIItemOptionsV2 opt{};
    opt.displayName=r.name; opt.context=&r;
    opt.callbacks.getCurrentValueDisplay=rowDisplay;
    opt.callbacks.getCurrentValueSelectedDisplay=rowSelectedDisplay;
    opt.callbacks.onSelected=rowSelected;
    opt.callbacks.restoreDefault=rowRestore;
    opt.callbacks.isMovementAllowed=rowMovement;
    opt.callbacks.onCloseCallback=rowNoop;
    opt.callbacks.onInput=rowInput;
    opt.callbacks.onDelete=rowNoop;
    WUPSConfigItemHandle item{};
    if (WUPSConfigAPI_Item_Create(opt,&item)!=WUPSCONFIG_API_RESULT_SUCCESS) return false;
    if (WUPSConfigAPI_Category_AddItem(root,item)==WUPSCONFIG_API_RESULT_SUCCESS) return true;
    WUPSConfigAPI_Item_Destroy(item);
    return false;
}
static const char *filterSnapshot(const ColorChannel &c,bool requested,bool isTV) {
    if (!requested) return "Off";
    if (gpuFault.load()) return "Fault";
    if (neutral(c)) {
        if (isTV && tv.percent.load()!=100) return tv.status.load()==1?"Gamma":"Pending";
        return "Neutral";
    }
    if (c.armed.load() && c.done.load()>0 && c.status.load()==1) return "Active";
    return c.armed.load()?"Waiting":"Stopped";
}
static WUPSConfigAPICallbackStatus menuOpened(WUPSConfigCategoryHandle root) {
    const bool tvProven = !tvColor.enabled.load() || neutral(tvColor) || (tvColor.armed.load() && tvColor.done.load() > 0);
    const bool drcProven = !drcColor.enabled.load() || neutral(drcColor) || (drcColor.armed.load() && drcColor.done.load() > 0);
    menuFastEligible.store(canFilter() && tvProven && drcProven && !gpuFault.load() && fastResumeEnabled.load());
    diagnosticRowsPresent=diagnosticsEnabled.load();
    if (diagnosticRowsPresent) {
        std::snprintf(diagState,sizeof(diagState),"%s | TV:%s DRC:%s",settings.enabled?"On":"Off",filterSnapshot(tvColor,settings.effectiveTV(),true),filterSnapshot(drcColor,settings.effectiveDRC(),false));
        std::snprintf(diagStorage,sizeof(diagStorage),"%s (%d/%d)",!storageLoadStatus.load()&&!storageSaveStatus.load()?"OK":"Error",storageLoadStatus.load(),storageSaveStatus.load());
        std::snprintf(diagFault,sizeof(diagFault),"%d First:%d",gpuFault.load()?1:0,firstGPUFault.load());
        std::snprintf(diagJoint,sizeof(diagJoint),"%u / %u / %u",(unsigned)pairedFrames.load(),(unsigned)pairedFallbacks.load(),(unsigned)scanQuerySaves.load());
        std::snprintf(diagTimes,sizeof(diagTimes),"Joint:%u TV:%u DRC:%u",(unsigned)pairedSampleUs.load(),(unsigned)samplePassTV.load(),(unsigned)samplePassDRC.load());
        std::snprintf(diagDrops,sizeof(diagDrops),"%u / %u",(unsigned)dropTVFrames.load(),(unsigned)dropDRCFrames.load());
    }
    menuActive.store(true); invalidateContext(); rearmRequested.store(false);
    tvColor.armed.store(false); drcColor.armed.store(false);
    auto section=[&](const char *title) { return WUPSConfigItemStub_AddToCategory(root,title)==WUPSCONFIG_API_RESULT_SUCCESS; };
    auto rows=[&](unsigned begin,unsigned end) { for(unsigned i=begin;i<end;++i) if(!addRow(root,menuRows[i])) return false; return true; };
    // Aroma draws stub labels at the regular left text origin. Leading spaces
    // approximate centering in its proportional font (estimated from the DRC
    // photo); a separate non-interactive stub supplies each blank row.
    if (!rows(0,1) || !section(" ") || !section("                     ---------------- TV ----------------") || !rows(1,7) ||
        !section(" ") || !section("                    ------------ GAMEPAD ------------") || !rows(7,17) ||
        !section(" ") || !section("                    ------------ SETTINGS ------------") || !rows(17,19) ||
        (diagnosticRowsPresent && (!section("---------- DIAGNOSTICS ----------") || !rows(19,25)))) {
        // If a menu allocation failed, do not leave rendering permanently paused.
        rearmRequested.store(true); invalidateContext(); menuActive.store(false);
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;
    }
    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}

static void request(GammaChannel &ch) {
    const int32_t p = ch.enabled.load() ? ch.percent.load() : 100;
    if (p != ch.lastRequested || (p == 100 && ch.retryRestore.load())) {
        ch.pending.store(p, std::memory_order_release);
        ch.lastRequested = p;
    }
}
static void arm(ColorChannel &c) {
    c.armed.store(false);
    if (!gpuFault.load()) {
        c.done.store(0); c.ms.store(0); c.status.store(0);
        c.armed.store(c.enabled.load());
    }
}
static void rearmFiltersLocked() {
    samplePassTV.store(0); samplePassDRC.store(0);
    // Menu close is an intentional rearm, not a standby interruption.
    lastMainSwap = 0;
    arm(tvColor);
    arm(drcColor);
    tvPreCopy = 0; drcPreCopy = 0;
    const bool fastMenu = menuFastEligible.exchange(false) && canFilter() && fastResumeEnabled.load() && !gpuFault.load();
    fastOutputWarmup.store(fastMenu);
    if (fastMenu) instantAroma.fetch_add(1, std::memory_order_relaxed);
    compactSkipsTV.store(0); compactSkipsDRC.store(0);
    queueSkipsTV.store(0); queueSkipsDRC.store(0);
    initialSkipsTV.store(0); initialSkipsDRC.store(0);
    cachedFenceSkipsTV.store(0); cachedFenceSkipsDRC.store(0);
    dualAttempts.store(0); dualCompleted.store(0);
    resetDRCDiag(); resetDRCReuseDiag();
    tvObserved.store(0); tvBefore.store(-1); tvAfter.store(-1); tvTile.store(0);
    scratchHits.store(0); scratchMisses.store(0);
    shaderHits.store(0); shaderMisses.store(0);
    stageCopy.store(0); stageSetup.store(0); stageDraw.store(0); stagePresent.store(0);
    flushSkips.store(0); initialWaitUs.store(0); flushUs.store(0); copyUs.store(0);
    batchedFrames.store(0); stateSetupUs.store(0);
    directTVFrames.store(0); scanUse.store(0);
    tvCopies = 0; tvCopyThread = nullptr; tvCopySafe = false; tvCopyContended.store(false);
    resetTVDiag();
}
static void menuClosed() {
    commitSettings();
    savePreferences();
    tv.enabled.store(tvColor.enabled.load());
    request(tv);
    // Preserve the request if the graphics hook currently owns the lock.
    rearmRequested.store(true);
    invalidateContext();
    menuActive.store(false);
    if (!colorBusy.test_and_set(std::memory_order_acquire)) {
        if (rearmRequested.exchange(false)) rearmFiltersLocked();
        colorBusy.clear(std::memory_order_release);
    }
}
static void reset(GammaChannel &ch) {
    ch.enabled.store(false); ch.percent.store(100); ch.pending.store(0);
    ch.writes.store(0); ch.status.store(-1); ch.baseMilli.store(0); ch.readMilli.store(0);
    ch.needsRestore = false; ch.baseline = 0.0f; ch.lastRequested = 100; ch.retryRestore.store(false);
}
ON_APPLICATION_START() {
    titleForeground.store(false); titleGateReady.store(false);
    resumeEligible.store(false); resumeCopyHazard.store(false); menuFastEligible.store(false);
    startupInterrupted.store(false); startupRestarts.store(0);
    validatedStarts.store(0); partialResumeOpens.store(0);
    queuedDrawTV.store(0); queuedDrawDRC.store(0);
    const auto policy = policyForStart(OSGetTitleID(), quickGameStart.load(), rapidGameStart.load());
    titleWarmupMs.store(policy.ms); titleWarmupFrames.store(policy.frames);
    lastMainSwap = 0; resumeGaps.store(0); foregroundReturns.store(0);
    foregroundReleases.store(0); duplicateAcquires.store(0); gateOpens.store(0);
    earlyRearms.store(0); initialSkipsTV.store(0); initialSkipsDRC.store(0);
    firstReadyCount.store(0); instantFG.store(0); instantAroma.store(0); fusedTV.store(0); fusedDRC.store(0);
    fastLevelsTV.store(0); fastLevelsDRC.store(0); textureHitsTV.store(0); textureHitsDRC.store(0);
    tvUnsafeCopies.store(0); drcUnsafeCopies.store(0); tvUnsupported.store(0); drcUnsupported.store(0);
    tvMissingTitle.store(0); drcMissingTitle.store(0); tvContextTitle.store(0); drcContextTitle.store(0);
    tvPassed.store(0); drcPassed.store(0); gatedSwaps.store(0);
    gammaPreWrites.store(0); rapidOpeningFrames.store(0); finalSkipsTV.store(0); finalSkipsDRC.store(0);
    stagingReleaseTV.store(0); stagingReleaseDRC.store(0); stagingRebuilds.store(0);
    resetDropTrace();
    pairedFrames.store(0); pairedFallbacks.store(0); pairedSampleUs.store(0);
    scanQuerySaves.store(0);
    // WUPS title boundary: the previous title heap is gone. Never free or reuse
    // its GPU allocations here. The fault latch remains set until plugin reload.
    tvColor.armed.store(false); drcColor.armed.store(false);
    tvScratch = {}; tvShaders = {}; drcScratch = {}; drcShaders = {};
    invalidateContext();
    rearmRequested.store(false);
    rearmFiltersLocked();
    resetTitleProgress(); titleGateReady.store(false); foregroundRearm.store(false); menuActive.store(false);
    titleForeground.store(true);
    // Reapply hardware gamma after the mandatory transition gate, using the captured
    // original baseline if it is still known (never multiply a modified value).
    tv.enabled.store(tvColor.enabled.load());
    const int32_t target = tv.enabled.load() ? tv.percent.load() : 100;
    tv.pending.store(target); tv.lastRequested = target;
}
ON_RELEASE_FOREGROUND() {
    // Stop new work immediately; never touch GPU memory from this callback.
    menuFastEligible.store(false);
    if (titleForeground.exchange(false)) {
        // A duplicate release must not overwrite the eligibility of the real one.
        const bool ready = titleGateReady.exchange(false);
        startupInterrupted.store(!ready && isQuickStartPolicy(titleWarmupMs.load()) && !menuActive.load() && !gpuFault.load());
        // A gate opening alone is not evidence that an active filter worked.
        const bool tvProven = !tvColor.enabled.load() || neutral(tvColor) || (tvColor.armed.load() && tvColor.done.load() > 0);
        const bool drcProven = !drcColor.enabled.load() || neutral(drcColor) || (drcColor.armed.load() && drcColor.done.load() > 0);
        resumeEligible.store(ready && tvProven && drcProven && !foregroundRearm.load() && !menuActive.load() && !gpuFault.load());
        foregroundReleases.fetch_add(1, std::memory_order_relaxed); invalidateContext();
    }
    titleGateReady.store(false);
}
ON_ACQUIRED_FOREGROUND() {
    // Duplicate acquired notifications are not a new foreground epoch.
    if (titleForeground.load()) { duplicateAcquires.fetch_add(1, std::memory_order_relaxed); return; }
    foregroundReturns.fetch_add(1, std::memory_order_relaxed);
    invalidateContext();
    resumeCopyHazard.store(false);
    titleGateReady.store(false); foregroundRearm.store(true);
    titleForeground.store(true);
}
ON_APPLICATION_REQUESTS_EXIT() {
    titleForeground.store(false); titleGateReady.store(false); resumeEligible.store(false); invalidateContext();
}
ON_APPLICATION_ENDS() {
    // No GX2 calls or heap frees from the lifecycle callback.
    titleForeground.store(false); titleGateReady.store(false); foregroundRearm.store(false); menuActive.store(false); resumeEligible.store(false); invalidateContext();
    tvColor.armed.store(false); drcColor.armed.store(false);
    rearmRequested.store(false); tv.pending.store(0);
}
INITIALIZE_PLUGIN() {
    reset(tv);
    loadPreferences();
    WUPSConfigAPIOptionsV1 options = {.name = "Screen Filter"};
    WUPSConfigAPI_Init(options, menuOpened, menuClosed);
}
