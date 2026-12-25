// SPDX-License-Identifier: CC0-1.0
/*
 * Clair EP in C++: the voice of packages/clair/src/clair.ts and the event
 * handling of its worklet (src/worklet.js), line for line, for the suite's
 * native pieces (GloriArp, Twirl's plugin). The browser and this render the
 * same samples, to rounding (cpp/test: the same events through both).
 *
 * Header only, no dependencies. Real-time safe once set up: setSampleRate()
 * allocates the voices and the room's delay lines; render(), midi() and
 * everything else after it allocates nothing and takes no lock.
 *
 *   clair::Synth s;
 *   s.setSampleRate(48000);
 *   s.setPatch(clair::bank(clair::kClearwater));   // glides there over ~6 ms, as the worklet does
 *   s.zones(0, 0, 2);                               // plain MIDI (no MPE zones), as GloriArp sends
 *   s.midi(bytes, 3);                               // at the start of the next render
 *   s.render(left, right, frames);                  // adds nothing: writes the block
 *
 * A host block with events inside it: render up to the event's frame, call midi(), render on (as the
 * worklet does). Channels are 0-based, as in MIDI's status byte.
 *
 * Clair EP 0.1 (Alex's kit, 2026-12-22), dedicated to the public domain under CC0 1.0 (../LICENSE).
 */

#ifndef CLAIR_HPP_INCLUDED
#define CLAIR_HPP_INCLUDED

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace clair {

/** The DSP's number type: double (the browser's, to rounding) unless CLAIR_REAL says otherwise, e.g. float on
 *  a chip with a single-precision FPU only (the Cardenza's ESP32-S3; build it with -fsingle-precision-constant too). */
#ifndef CLAIR_REAL
#define CLAIR_REAL double
#endif
using real = CLAIR_REAL;

/** Frames between updates of a voice's slow terms (modulation indices, brightness, strike, envelope floor,
 *  level), ramped linearly in between; the oscillators, the pitch glide, the attack and the gate run every frame.
 *  1, the default, is the browser's sound to rounding (cpp/test); a chip short of cycles builds with 16
 *  (0.36 ms at 44.1 kHz: the Cardenza). */
#ifndef CLAIR_CONTROL_FRAMES
#define CLAIR_CONTROL_FRAMES 1
#endif
static constexpr int kControlFrames = CLAIR_CONTROL_FRAMES;
static_assert(kControlFrames >= 1 && kControlFrames <= 128, "CLAIR_CONTROL_FRAMES: 1 to 128");

// ── Patches ─────────────────────────────────────────────────────────────────

struct Patch {
    real body = .49, bell = .61, ratio = 14, stretch = .18, strike = .52, decay = 3.1,
           ring = .55, release = .34, shimmer = .32, space = .19, tremolo = .08,
           sustain = .06, slide = .8, press = .7, breath = .5, velocity = .75, trim = 1;

    static constexpr int kCount = 17;
    real* begin() noexcept { return &body; }
    const real* begin() const noexcept { return &body; }
};
static_assert(sizeof(Patch) == Patch::kCount * sizeof(real), "Patch must be its 17 numbers, in order");

/** Each number's range (clair.ts limits), in Patch's order. */
static constexpr double kLimits[Patch::kCount][2] = {
    { 0, 1 }, { 0, 1 }, { 1, 18 }, { 0, 1 }, { 0, 1 }, { .25, 9 },
    { .06, 3 }, { .04, 2 }, { 0, 1 }, { 0, 1 }, { 0, 1 },
    { 0, 1 }, { 0, 1 }, { 0, 1 }, { 0, 1 }, { 0, 1 }, { .2, 1.5 },
};

/** A patch with every number in its range (clair.ts patch()). */
inline Patch clamped(Patch p) noexcept
{
    real* x = p.begin();
    for (int k = 0; k < Patch::kCount; ++k)
        if (std::isfinite(x[k])) x[k] = (real) std::max(kLimits[k][0], std::min(kLimits[k][1], (double) x[k]));
        else x[k] = Patch {}.begin()[k];
    return p;
}

/** The six sounds, in the kit's order (dist/patches.json). */
enum Sound : int { kClearwater = 0, kVelvetCurrent, kIceLantern, kPocketWire, kAirChoir, kOrbitGlass, kSoundCount };

inline const char* soundName(const int s) noexcept
{
    static const char* const names[kSoundCount] = { "Clearwater", "Velvet Current", "Ice Lantern", "Pocket Wire", "Air Choir", "Orbit Glass" };
    return s >= 0 && s < kSoundCount ? names[s] : "";
}

/** A sound by its name (as the pages store it), or -1. */
inline int soundIndex(const char* name) noexcept
{
    if (name == nullptr) return -1;
    for (int s = 0; s < kSoundCount; ++s)
        if (std::strcmp(name, soundName(s)) == 0) return s;
    return -1;
}

inline Patch bank(const int s) noexcept
{
    Patch p;
    switch (s)
    {
    case kVelvetCurrent:
        p.body = .68; p.bell = .23; p.strike = .27; p.ratio = 7; p.stretch = .08; p.ring = .26;
        p.decay = 2.5; p.shimmer = .16; p.tremolo = .49; p.space = .13; p.sustain = .04; p.trim = 1.02;
        break;
    case kIceLantern:
        p.body = .16; p.bell = .84; p.strike = .57; p.ratio = 10; p.stretch = .52; p.ring = 1.56;
        p.decay = 3.9; p.shimmer = .52; p.space = .32; p.sustain = .02; p.release = .69; p.trim = .95;
        break;
    case kPocketWire:
        p.body = .93; p.bell = .5; p.strike = .92; p.ratio = 5; p.stretch = .04; p.ring = .19;
        p.decay = 1.08; p.release = .14; p.shimmer = .06; p.space = .04; p.sustain = 0; p.velocity = .62; p.trim = 1.32;
        break;
    case kAirChoir:
        p.body = .24; p.bell = .39; p.strike = .14; p.ratio = 4; p.stretch = .25; p.ring = 1.15;
        p.decay = 3.7; p.release = .62; p.shimmer = .6; p.space = .34; p.sustain = .39; p.breath = .94; p.press = .94; p.trim = .86;
        break;
    case kOrbitGlass:
        p.body = .39; p.bell = .82; p.strike = .68; p.ratio = 6; p.stretch = .91; p.ring = 1.25;
        p.decay = 2.25; p.release = .52; p.shimmer = .35; p.space = .24; p.tremolo = .28; p.sustain = .12; p.trim = .99;
        break;
    default: break;   // Clearwater: the defaults
    }
    return p;
}

inline real equal(const real n) noexcept { return 440.0 * std::pow(2.0, (n - 69.0) / 12.0); }

// ── The voice ───────────────────────────────────────────────────────────────

namespace detail {

inline real unit(const real x) noexcept { return std::max(real(0), std::min(real(1), x)); }

/** The kit's sine table: 4097 float32 values (as its Float32Array), read as `real`. Filled by makeWave(), which
 *  Synth::setSampleRate() calls: not a function's static, whose guard is tested at every read (a locked library
 *  call on chips without hardware atomics: 6 us a sine on the ESP32-S3, measured), and not built by a constructor
 *  before main (floating point there faults on some chips: the ESP32-S3 under ESP-IDF's startup). */
inline float gWave[4097];
inline bool gWaveMade = false;
inline void makeWave() noexcept
{
    if (gWaveMade) return;
    for (int i = 0; i <= 4096; ++i) gWave[i] = (float) std::sin(i * 3.14159265358979323846L / 2048);
    gWaveMade = true;
}
inline const float* wave() noexcept { return gWave; }

/** std::floor for |x| < 2^31, inline: a library call on chips without a floor instruction (the ESP32-S3). */
inline real floorOf(const real x) noexcept
{
    const int i = (int) x;
    return (real) (i - (x < (real) i));
}

inline real sine(real x) noexcept
{
    const float* w = wave();
    x = (x - floorOf(x)) * 4096;
    const int i = (int) x;
    return (real) w[i] + (x - i) * ((real) w[i + 1] - (real) w[i]);
}

struct Channel {
    real bend = 0, range = 48, y = 0, z = 0;
    bool damper = false;
    int msb = 127, lsb = 127;
    real vol = 1, exp = 1;
};
inline Channel channel(const real range) noexcept { Channel c; c.range = range; return c; }

struct Voice {
    int ch = 0, n = 0;
    bool down = false, pedal = false, live = false;
    int64_t start = 0, off = -1;
    real lift = .5;
    real poly = -1, baseHz = 440, hz = 440, target = 440, vel = 0, gain = 0, y = 0, z = 0, v = 1;
    real a = 0, m = 0, h = 0, b = 0, e = 1, t = 1, hit = 1, attack = 0, gate = 1;
    bool glide = false;
    real pan = 0, level = 1, last = 0, toY = 0, toZ = 0, toV = 1;
    // The slow terms as last used (kControlFrames > 1: each chunk ramps from these); kSlow while unset.
    real slow[7] = {};
    bool slowSet = false;
};

} // namespace detail

/** No pan or level given with an event: the voice's own (pan by pitch, level 1). */
static constexpr double kUnset = 1e300L;  // L: the same value under -fsingle-precision-constant

class Synth {
public:
    static constexpr int kMaxVoices = 64;

    /** Set up for a rate (allocates; not on the audio thread). Clears everything but the patch and settings. */
    void setSampleRate(const real rate, const int polyphony = 32)
    {
        detail::makeWave();
        fRate = rate;
        fPolyphony = std::max(1, std::min(kMaxVoices, polyphony));
        const size_t len = (size_t) std::ceil(rate * .12);
        fDl.assign(len, 0.0f);
        fDr.assign(len, 0.0f);
        fW = 0; fWetL = fWetR = 0; fPhase = 0; fSteal = 0;
        fSm = 1 - std::exp(-1 / (rate * .003));
        fFast = 1 - std::exp(-1 / (rate * .00048));
        fTap1 = (int) std::floor(.0713 * rate + .5);
        fTap2 = (int) std::floor(.0937 * rate + .5);
        fBlockPos = 0;
        fFrame = 0;
        for (int i = 0; i < 16; ++i) fChannels[i] = detail::channel(zone(i) == i ? 2 : fMemberRange);
        panic();
    }

    real sampleRate() const noexcept { return fRate; }

    /** A new patch: straight away when nothing sounds, else gliding there (the worklet's ~6 ms per 128-frame block). */
    void setPatch(const Patch& p) noexcept
    {
        fGoal = clamped(p);
        fGoing = true;
        if (! anyLive()) { fP = fGoal; fGoing = false; }
    }
    /** The patch now, mid-glide included. */
    const Patch& patch() const noexcept { return fP; }

    void setLegato(const bool on) noexcept { fLegato = on; }
    void setGlideMs(const real ms) noexcept { fGlideMs = ms; }
    void setVolume(const real v) noexcept { fVolume = v; }

    /** 128 frequencies (Hz) by key, or 16 × 128 by channel then key (0 filters a key). False if refused. */
    bool tune(const double* hz, const int count) noexcept
    {
        if (count != 128 && count != 2048) return false;
        for (int i = 0; i < count; ++i) if (! std::isfinite(hz[i]) || hz[i] < 0 || hz[i] > 1e6) return false;
        std::copy(hz, hz + count, fTuning);
        fTuningCount = count;
        for (int i = 0; i < fPolyphony; ++i)
        {
            detail::Voice& v = fVoices[i];
            if (! (v.live && v.pedal)) continue;
            const real ratio = frequency(v.ch, v.n);
            if (ratio != 0 && v.baseHz != 0) v.target *= ratio / v.baseHz;
            if (ratio != 0) v.baseHz = ratio;
        }
        return true;
    }

    /** MPE zones: `lo` members below channel 1's manager, `hi` above channel 16's; (0, 0) is plain MIDI. */
    void zones(const int lo, const int hi, const real range) noexcept
    {
        if (lo < 0 || hi < 0 || lo + hi > ((lo && hi) ? 14 : 15)) return;
        fLower = lo; fUpper = hi; fMemberRange = range;
        panic();
        for (int i = 0; i < 16; ++i) fChannels[i] = detail::channel(zone(i) == i ? 2 : range);
    }
    void zones(const int lo, const int hi) noexcept { zones(lo, hi, fMemberRange); }

    void panic() noexcept
    {
        for (int i = 0; i < kMaxVoices; ++i) fVoices[i].live = fVoices[i].down = fVoices[i].pedal = false;
        for (detail::Channel& c : fChannels) { c.damper = false; c.bend = c.y = c.z = 0; c.exp = c.vol = 1; }
        fBreath = -1; fAir = fBreathActive = 0;
        std::fill(fDl.begin(), fDl.end(), 0.0f);
        std::fill(fDr.begin(), fDr.end(), 0.0f);
        fWetL = fWetR = fSteal = 0;
    }

    /** One MIDI message (status byte first), at the current position. pan -1..1 and level as clair.ts's on(). */
    void midi(const uint8_t* data, const int size, const double pan = kUnset, const double level = kUnset) noexcept
    {
        if (size < 1) return;
        const int status = data[0], c = status & 15, op = status >> 4;
        const int a = size > 1 ? data[1] & 127 : 0, b = size > 2 ? data[2] & 127 : 0;
        detail::Channel& s = fChannels[c];
        if (op == 9 && b) { on(c, a, b / 127.0, pan, level == kUnset ? 1 : level); return; }
        if (op == 8 || op == 9)
        {
            detail::Voice* old = nullptr;
            for (int i = 0; i < fPolyphony; ++i)
            {
                detail::Voice& v = fVoices[i];
                if (v.live && v.down && v.ch == c && v.n == a && (! old || old->start > v.start)) old = &v;
            }
            if (old) off(*old, op == 8 ? b / 127.0 : .5);
        }
        else if (op == 14) s.bend = ((b << 7) + a - 8192) / 8192.0;
        else if (op == 13) s.z = a / 127.0;
        else if (op == 10) { for (int i = 0; i < fPolyphony; ++i) { detail::Voice& v = fVoices[i]; if (v.live && v.down && v.n == a && v.ch == c) v.poly = b / 127.0; } }
        else if (op == 11)
        {
            if (a == 74) s.y = (b - 64) / 64.0;
            if (a == 2) fBreath = b / 127.0;
            if (a == 7) s.vol = b / 127.0;
            if (a == 11) s.exp = b / 127.0;
            if (a == 101) s.msb = b;
            if (a == 100) s.lsb = b;
            if (a == 98 || a == 99) s.msb = 127;
            if (s.msb == 0 && s.lsb == 0)
            {
                if (a == 6) s.range = b;
                if (a == 38) s.range = std::floor(s.range) + b / 100.0;
            }
            if (a == 6 && ! s.msb && s.lsb == 6 && b <= 15)
            {
                auto other = [b](int n) { return b == 0 ? n : std::max(0, std::min(n, 14 - b)); };
                if (c == 0) zones(b, other(fUpper));
                if (c == 15) zones(other(fLower), b);
            }
            if (a == 121) { const real range = s.range; fChannels[c] = detail::channel(range); fBreath = -1; }
            if (a == 64) fChannels[c].damper = b >= 64;
            if (a == 64 || a == 121 || a == 120 || a == 123)
                for (int i = 0; i < fPolyphony; ++i)
                {
                    detail::Voice& v = fVoices[i];
                    if (! v.live || (c != v.ch && c != zone(v.ch))) continue;
                    if (a == 120) v.live = v.down = v.pedal = false;
                    if (a == 123 && v.down) off(v, .5);
                    if (v.pedal && ! fChannels[v.ch].damper && ! fChannels[zone(v.ch)].damper) v.pedal = false;
                }
        }
    }

    /** Write `frames` stereo samples (replacing what's there), in the worklet's 128-frame blocks for the patch's glide. */
    void render(float* left, float* right, uint32_t frames) noexcept
    {
        uint32_t done = 0;
        while (done < frames)
        {
            if (fBlockPos == 0) glidePatch();
            const uint32_t n = std::min<uint32_t>(frames - done, 128 - fBlockPos);
            renderSpan(left + done, right + done, n);
            fBlockPos = (fBlockPos + n) % 128;
            done += n;
        }
    }

    /** One 128-frame block over several cores (render() does it on one): beginBlock(); renderVoices(k, n, ...) for
     *  each part k of n, each into its own buffers and on any core, all before the next call here; then endBlock()
     *  with part 0's buffers and the others' sum. No midi(), setPatch() or other call meanwhile. Not mixed with
     *  render() mid-block: use one way or the other. */
    static constexpr uint32_t kBlock = 128;
    void beginBlock() noexcept { glidePatch(); }
    void renderVoices(const int part, const int parts, float* left, float* right) noexcept { voicesSpan(left, right, kBlock, part, parts); }
    void endBlock(float* left, float* right, const float* otherLeft, const float* otherRight) noexcept
    {
        for (uint32_t i = 0; i < kBlock; ++i) { left[i] += otherLeft[i]; right[i] += otherRight[i]; }
        mixSpan(left, right, kBlock);
    }

    bool anyLive() const noexcept
    {
        for (int i = 0; i < fPolyphony; ++i) if (fVoices[i].live) return true;
        return false;
    }
    int liveCount() const noexcept
    {
        int k = 0;
        for (int i = 0; i < fPolyphony; ++i) k += fVoices[i].live;
        return k;
    }

private:
    real fRate = 48000;
    int fPolyphony = 32;
    Patch fP, fGoal;
    bool fGoing = false;
    detail::Voice fVoices[kMaxVoices];
    detail::Channel fChannels[16];
    int fLower = 15, fUpper = 0;
    real fMemberRange = 48;
    bool fLegato = false;
    real fGlideMs = 44, fBreath = -1, fAir = 0, fBreathActive = 0, fVolume = .78;
    int64_t fFrame = 0;
    real fTuning[2048];
    int fTuningCount = 128;
    std::vector<float> fDl, fDr;
    size_t fW = 0;
    real fWetL = 0, fWetR = 0, fPhase = 0, fSteal = 0, fSm = 0, fFast = 0;
    int fTap1 = 0, fTap2 = 0;
    uint32_t fBlockPos = 0;

public:
    Synth() noexcept
    {
        for (int n = 0; n < 128; ++n) fTuning[n] = equal(n);
        for (int i = 0; i < 16; ++i) fChannels[i] = detail::channel(i ? 48 : 2);
    }

private:
    int zone(const int ch) const noexcept
    {
        if (fLower && ch <= fLower) return 0;
        if (fUpper && ch >= 15 - fUpper) return 15;
        return ch;
    }

    real frequency(const int c, const int n) const noexcept { return fTuning[n + (fTuningCount == 128 ? 0 : 128 * c)]; }

    // The worklet's patch glide, once per 128 frames.
    void glidePatch() noexcept
    {
        if (! fGoing) return;
        const real a = 1 - std::exp(-128 / (fRate * .006));
        bool left = false;
        real* p = fP.begin();
        const real* g = fGoal.begin();
        for (int k = 0; k < Patch::kCount; ++k)
        {
            const real d = g[k] - p[k];
            if (std::fabs(d) > .00001) { left = true; p[k] += d * a; }
            else p[k] = g[k];
        }
        if (! left) fGoing = false;
    }

    void on(const int c, const int n, const real velocity, const double pan, const double level) noexcept
    {
        const real hz = frequency(c, n);
        if (hz == 0) return;
        detail::Voice* v = nullptr;
        // Each MPE member can be a separate melodic line. Never merge a block chord on ch 1.
        if (fLegato && zone(c) != c)
        {
            for (int i = 0; i < fPolyphony; ++i)
            {
                detail::Voice& u = fVoices[i];
                if (u.live && u.ch == c && u.n != n &&
                    (u.down || (! u.pedal && fFrame - u.off < .032 * fRate && u.gate > .3)) &&
                    (! v || u.start > v->start)) v = &u;
            }
        }
        if (v)
        {
            v->n = n; v->down = true; v->off = -1; v->start = fFrame; v->pedal = false; v->poly = -1;
            v->vel = velocity; v->glide = true;
            return;
        }
        real score = std::numeric_limits<real>::infinity();
        for (int i = 0; i < fPolyphony; ++i)
        {
            detail::Voice& u = fVoices[i];
            if (! u.live) { v = &u; break; }
            const real weight = (u.down ? 4 : u.pedal ? 2 : 0) + u.gate * (.1 + u.e) * (.1 + u.vel);
            if (weight < score) { score = weight; v = &u; }
        }
        if (! v) return;
        if (v->live) fSteal += v->last;
        v->live = v->down = true; v->pedal = v->glide = false; v->ch = c; v->n = n; v->vel = velocity; v->poly = -1;
        v->start = fFrame; v->off = -1; v->a = v->m = v->h = v->b = v->attack = v->last = 0; v->slowSet = false;
        v->gate = v->e = v->t = v->hit = 1;
        v->pan = pan == kUnset ? std::max(real(-.36), std::min(real(.36), real((n - 60) * .009))) : (real) std::max(double(-1), std::min(double(1), pan));
        v->level = (real) level;
        targets(*v);
        v->hz = v->target;
    }

    void targets(detail::Voice& v) noexcept
    {
        const detail::Channel& c = fChannels[v.ch];
        const int manager = zone(v.ch);
        const detail::Channel& g = fChannels[manager];
        const bool member = manager != v.ch;
        const real f = frequency(v.ch, v.n);
        if (f != 0) v.baseHz = f;
        if (f != 0) v.target = std::min(fRate * .47, f * std::pow(2.0, (c.bend * c.range + (member ? g.bend * g.range : 0)) / 12));
        const real y = c.y + (member ? g.y : 0), z = detail::unit((v.poly >= 0 ? v.poly : c.z) + (member ? g.z : 0));
        const real vol = c.vol * c.exp * (member ? g.vol * g.exp : 1);
        if (v.attack == 0) { v.y = y; v.z = z; v.v = vol; v.gain = v.vel; }
        v.toY = y; v.toZ = z; v.toV = vol;
    }

    void off(detail::Voice& v, const real lift) noexcept
    {
        targets(v);
        v.down = false; v.lift = lift; v.off = fFrame;
        v.pedal = fChannels[v.ch].damper || fChannels[zone(v.ch)].damper;
        // Freeze member expression on lift. A reused channel must not bend the tail.
    }

    void renderSpan(float* left, float* right, const uint32_t count) noexcept
    {
        voicesSpan(left, right, count, 0, 1);
        mixSpan(left, right, count);
    }

    /** The voices `part`, `part + parts`, ... into left and right (replacing what's there). */
    void voicesSpan(float* left, float* right, const uint32_t count, const int part, const int parts) noexcept
    {
        using detail::unit;
        using detail::sine;
        const real rate = fRate, sm = fSm;
        const Patch p = fP;   // copies, like the members below: left and right are floats, which could alias them
        const real breathOn = fBreath < 0 ? 0 : 1, fast = fFast;
        std::fill(left, left + count, 0.0f);
        std::fill(right, right + count, 0.0f);
        const real airTo = std::max(real(0), fBreath), air0 = fAir;
        const real perFrame = 1 / rate, perRatio = 1 / (p.ratio + 1);   // divisions out of the loops: library calls on some chips
        const real glide = 1 - std::exp(-3 / (rate * std::max(real(.0005), real(fGlideMs * .001))));
        for (int vi = part; vi < fPolyphony; vi += parts)
        {
            detail::Voice& v = fVoices[vi];
            if (! v.live) continue;
            real y = v.toY, z = v.toZ, vol = v.toV;
            if (v.down) { targets(v); y = v.toY; z = v.toZ; vol = v.toV; }
            const real speed = std::pow(2.0, (v.n - 60) / 57.0) / rate;
            const real d = std::exp(-3 * speed / p.decay), t = std::exp(-3 * speed / p.ring);
            const real k = std::exp(-speed / .033), rel = std::exp(-6 * (.57 + v.lift) / (rate * p.release));
            const real bend = v.glide ? glide : sm;
            real air = air0, active = fBreathActive;
            // The loop runs on a copy (kept in registers: left and right are floats too, which could alias the
            // voice's fields), written back after it.
            detail::Voice u = v;
            // Per chunk: the smoothers and decays at the chunk's rate (exactly the per-frame ones when it is 1).
            const int K = kControlFrames;
            const real smK = K == 1 ? sm : real(1 - std::pow(1 - sm, real(K)));
            const real dK = K == 1 ? d : real(std::pow(d, real(K))), tK = K == 1 ? t : real(std::pow(t, real(K)));
            const real kK = K == 1 ? k : real(std::pow(k, real(K)));
            enum { kBodyIndex, kIndex, kBite, kColour, kEnv, kAmp, kControl, kSlow };
            real slow[kSlow], step[kSlow] = {};
            for (int q = 0; q < kSlow; ++q) slow[q] = u.slow[q];
            real tone = 0, band = 0;   // held through a chunk
            uint32_t j = 0, n = 0;
            for (uint32_t i = 0; i < count; ++i)
            {
                u.hz += (u.target - u.hz) * bend;
                const real f = u.hz * perFrame;
                if (j == 0)
                {
                    n = std::min<uint32_t>(uint32_t(K), count - i);
                    u.y += (y - u.y) * smK; u.z += (z - u.z) * smK; u.v += (vol - u.v) * smK; u.gain += (u.vel - u.gain) * smK;
                    air += (airTo - air) * smK; active += (breathOn - active) * smK;
                    const real perCycle = 1 / f, press = u.z * p.press, lift = u.y * p.slide, wind = air * p.breath;
                    const real energy = unit(.78 * press + .76 * wind);
                    const real vel = 1 - p.velocity * (1 - u.gain);
                    const real open = unit(.47 + .55 * lift + .29 * energy);
                    const real key = unit((.46 * perCycle - 1.3) * perRatio);
                    real now[kSlow];
                    now[kBodyIndex] = p.body * (.20 + .66 * open + .7 * vel * (u.t + .48 * u.hit) + .35 * energy) * unit((.47 * perCycle - 1) * .2);
                    const real edge = unit(.21 + .78 * open + .19 * energy) * p.bell;
                    now[kIndex] = key * edge * (.25 + (1.02 * vel + 1.03 * vel * vel) * u.t + .59 * vel * u.hit + 1.15 * std::max(real(0), lift) + .86 * energy);
                    now[kBite] = unit((.46 * perCycle - 2) * .2) * p.strike * u.hit * vel;
                    now[kColour] = (.05 + .19 * open) * p.body;
                    const real floor_ = unit(p.sustain + .56 * energy + .14 * std::max(lift, real(0)));
                    now[kEnv] = u.e + (1 - u.e) * floor_;
                    now[kAmp] = .168 * p.trim * u.level * std::sqrt(vel) * (.33 + .67 * vel);
                    now[kControl] = (1 + .54 * press) * (1 + p.breath * (1.36 * air - .86 * active));
                    tone = unit(.46 * perCycle - 2);
                    band = unit(.48 * perCycle - 1);
                    if (K == 1 || ! u.slowSet) { for (int q = 0; q < kSlow; ++q) slow[q] = now[q]; u.slowSet = true; }
                    else for (int q = 0; q < kSlow; ++q) step[q] = (now[q] - slow[q]) / real(n);
                }
                if (K > 1) for (int q = 0; q < kSlow; ++q) slow[q] += step[q];
                // Parallel phase-modulation pairs + a short struck, slightly stretched partial.
                const real core = sine(u.a + .159155 * slow[kBodyIndex] * sine(u.m));
                const real tine = sine(u.a + .159155 * slow[kIndex] * sine(u.h));
                const real octave = sine(2 * u.a);
                const real strike = slow[kBite] * (.33 * sine(u.b) + .18 * octave);
                const real body = core * .56 + tine * .44 + slow[kColour] * octave * tone;
                u.attack += (1 - u.attack) * fast;
                if (! u.down && ! u.pedal) u.gate *= rel;
                else u.gate += (1 - u.gate) * sm;
                const real amp = slow[kAmp] * u.attack * u.gate * u.v;
                const real sample = (body * slow[kEnv] + strike) * amp * slow[kControl] * band;
                u.last = sample;
                left[i] += sample * (1 - u.pan);
                right[i] += sample * (1 + u.pan);
                u.a += f; u.a -= detail::floorOf(u.a);
                u.m += f * 2; u.m -= detail::floorOf(u.m);
                u.h += f * (p.ratio + p.stretch * .071) + .47 * p.stretch * perFrame; u.h -= detail::floorOf(u.h);
                u.b += f * (3.003 + 3.78 * p.stretch); u.b -= detail::floorOf(u.b);
                if (++j == n) { j = 0; u.e *= dK; u.t *= tK; u.hit *= kK; }
                if (u.gate < .0001) { u.live = false; break; }
            }
            for (int q = 0; q < kSlow; ++q) u.slow[q] = slow[q];
            v = u;
            if (std::fabs(v.target - v.hz) < .01) v.glide = false;
        }
    }

    /** The room, the tremolo and the soft clip, on the voices' sum in left and right; then the next frame. */
    void mixSpan(float* left, float* right, const uint32_t count) noexcept
    {
        using detail::sine;
        const real rate = fRate, sm = fSm;
        const Patch p = fP;
        const real breathOn = fBreath < 0 ? 0 : 1;
        const real airTo = std::max(real(0), fBreath);
        const real perFrame = 1 / rate;
        float* const l = fDl.data();
        float* const r = fDr.data();
        const size_t len = fDl.size();
        real fAirNow = fAir, breathActive = fBreathActive, steal = fSteal, wetL = fWetL, wetR = fWetR, phase = fPhase;
        size_t at = fW;
        const real volume = fVolume;
        for (uint32_t i = 0; i < count; ++i)
        {
            fAirNow += (airTo - fAirNow) * sm; breathActive += (breathOn - breathActive) * sm;
            real a = left[i] + steal, b = right[i] + steal;
            steal *= .94;
            const size_t w = at;
            const real ph = phase;
            const real x = (w + len - rate * (.012 + .0024 * sine(ph))), y = (w + len - rate * (.015 + .0027 * sine(ph + .31)));
            const size_t ix = (size_t) x, iy = (size_t) y;
            const real cl = l[ix % len] * (1 - x + ix) + l[(ix + 1) % len] * (x - ix);
            const real cr = r[iy % len] * (1 - y + iy) + r[(iy + 1) % len] * (y - iy);
            wetL += .31 * (r[(w + len - fTap1) % len] - wetL);
            wetR += .31 * (l[(w + len - fTap2) % len] - wetR);
            l[w] = (float) (a + .56 * wetL); r[w] = (float) (b + .51 * wetR);
            const real t = p.tremolo * sine(ph * 11);
            a = (a + p.shimmer * .57 * cl + p.space * .77 * wetL) * (1 + .44 * t) * volume;
            b = (b + p.shimmer * .57 * cr + p.space * .77 * wetR) * (1 - .44 * t) * volume;
            left[i] = (float) (a / std::sqrt(1 + a * a));
            right[i] = (float) (b / std::sqrt(1 + b * b));
            at = (w + 1) % len;
            phase += .39 * perFrame;
            if (phase >= 1) phase--;
        }
        fAir = fAirNow; fBreathActive = breathActive; fSteal = steal; fWetL = wetL; fWetR = wetR; fPhase = phase; fW = at;
        fFrame += count;
    }
};

} // namespace clair

#endif // CLAIR_HPP_INCLUDED
