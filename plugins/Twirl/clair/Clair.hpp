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
#include <vector>

namespace clair {

// ── Patches ─────────────────────────────────────────────────────────────────

struct Patch {
    double body = .49, bell = .61, ratio = 14, stretch = .18, strike = .52, decay = 3.1,
           ring = .55, release = .34, shimmer = .32, space = .19, tremolo = .08,
           sustain = .06, slide = .8, press = .7, breath = .5, velocity = .75, trim = 1;

    static constexpr int kCount = 17;
    double* begin() noexcept { return &body; }
    const double* begin() const noexcept { return &body; }
};
static_assert(sizeof(Patch) == Patch::kCount * sizeof(double), "Patch must be its 17 numbers, in order");

/** Each number's range (clair.ts limits), in Patch's order. */
static constexpr double kLimits[Patch::kCount][2] = {
    { 0, 1 }, { 0, 1 }, { 1, 18 }, { 0, 1 }, { 0, 1 }, { .25, 9 },
    { .06, 3 }, { .04, 2 }, { 0, 1 }, { 0, 1 }, { 0, 1 },
    { 0, 1 }, { 0, 1 }, { 0, 1 }, { 0, 1 }, { 0, 1 }, { .2, 1.5 },
};

/** A patch with every number in its range (clair.ts patch()). */
inline Patch clamped(Patch p) noexcept
{
    double* x = p.begin();
    for (int k = 0; k < Patch::kCount; ++k)
        if (std::isfinite(x[k])) x[k] = std::max(kLimits[k][0], std::min(kLimits[k][1], x[k]));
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

inline double equal(const double n) noexcept { return 440.0 * std::pow(2.0, (n - 69.0) / 12.0); }

// ── The voice ───────────────────────────────────────────────────────────────

namespace detail {

inline double unit(const double x) noexcept { return std::max(0.0, std::min(1.0, x)); }

/** The kit's sine table: 4097 float32 values (as its Float32Array), read in double. */
inline const float* wave() noexcept
{
    static const struct Table {
        float v[4097];
        Table() noexcept { for (int i = 0; i <= 4096; ++i) v[i] = (float) std::sin(i * 3.14159265358979323846 / 2048); }
    } table;
    return table.v;
}

inline double sine(double x) noexcept
{
    const float* w = wave();
    x = (x - std::floor(x)) * 4096;
    const int i = (int) x;
    return (double) w[i] + (x - i) * ((double) w[i + 1] - (double) w[i]);
}

struct Channel {
    double bend = 0, range = 48, y = 0, z = 0;
    bool damper = false;
    int msb = 127, lsb = 127;
    double vol = 1, exp = 1;
};
inline Channel channel(const double range) noexcept { Channel c; c.range = range; return c; }

struct Voice {
    int ch = 0, n = 0;
    bool down = false, pedal = false, live = false;
    int64_t start = 0, off = -1;
    double lift = .5;
    double poly = -1, baseHz = 440, hz = 440, target = 440, vel = 0, gain = 0, y = 0, z = 0, v = 1;
    double a = 0, m = 0, h = 0, b = 0, e = 1, t = 1, hit = 1, attack = 0, gate = 1;
    bool glide = false;
    double pan = 0, level = 1, last = 0, toY = 0, toZ = 0, toV = 1;
};

} // namespace detail

/** No pan or level given with an event: the voice's own (pan by pitch, level 1). */
static constexpr double kUnset = 1e300;

class Synth {
public:
    static constexpr int kMaxVoices = 64;

    /** Set up for a rate (allocates; not on the audio thread). Clears everything but the patch and settings. */
    void setSampleRate(const double rate, const int polyphony = 32)
    {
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

    double sampleRate() const noexcept { return fRate; }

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
    void setGlideMs(const double ms) noexcept { fGlideMs = ms; }
    void setVolume(const double v) noexcept { fVolume = v; }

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
            const double ratio = frequency(v.ch, v.n);
            if (ratio != 0 && v.baseHz != 0) v.target *= ratio / v.baseHz;
            if (ratio != 0) v.baseHz = ratio;
        }
        return true;
    }

    /** MPE zones: `lo` members below channel 1's manager, `hi` above channel 16's; (0, 0) is plain MIDI. */
    void zones(const int lo, const int hi, const double range) noexcept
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
            if (a == 121) { const double range = s.range; fChannels[c] = detail::channel(range); fBreath = -1; }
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
    double fRate = 48000;
    int fPolyphony = 32;
    Patch fP, fGoal;
    bool fGoing = false;
    detail::Voice fVoices[kMaxVoices];
    detail::Channel fChannels[16];
    int fLower = 15, fUpper = 0;
    double fMemberRange = 48;
    bool fLegato = false;
    double fGlideMs = 44, fBreath = -1, fAir = 0, fBreathActive = 0, fVolume = .78;
    int64_t fFrame = 0;
    double fTuning[2048];
    int fTuningCount = 128;
    std::vector<float> fDl, fDr;
    size_t fW = 0;
    double fWetL = 0, fWetR = 0, fPhase = 0, fSteal = 0, fSm = 0, fFast = 0;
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

    double frequency(const int c, const int n) const noexcept { return fTuning[n + (fTuningCount == 128 ? 0 : 128 * c)]; }

    // The worklet's patch glide, once per 128 frames.
    void glidePatch() noexcept
    {
        if (! fGoing) return;
        const double a = 1 - std::exp(-128 / (fRate * .006));
        bool left = false;
        double* p = fP.begin();
        const double* g = fGoal.begin();
        for (int k = 0; k < Patch::kCount; ++k)
        {
            const double d = g[k] - p[k];
            if (std::fabs(d) > .00001) { left = true; p[k] += d * a; }
            else p[k] = g[k];
        }
        if (! left) fGoing = false;
    }

    void on(const int c, const int n, const double velocity, const double pan, const double level) noexcept
    {
        const double hz = frequency(c, n);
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
        double score = HUGE_VAL;
        for (int i = 0; i < fPolyphony; ++i)
        {
            detail::Voice& u = fVoices[i];
            if (! u.live) { v = &u; break; }
            const double weight = (u.down ? 4 : u.pedal ? 2 : 0) + u.gate * (.1 + u.e) * (.1 + u.vel);
            if (weight < score) { score = weight; v = &u; }
        }
        if (! v) return;
        if (v->live) fSteal += v->last;
        v->live = v->down = true; v->pedal = v->glide = false; v->ch = c; v->n = n; v->vel = velocity; v->poly = -1;
        v->start = fFrame; v->off = -1; v->a = v->m = v->h = v->b = v->attack = v->last = 0;
        v->gate = v->e = v->t = v->hit = 1;
        v->pan = pan == kUnset ? std::max(-.36, std::min(.36, (n - 60) * .009)) : std::max(-1.0, std::min(1.0, pan));
        v->level = level;
        targets(*v);
        v->hz = v->target;
    }

    void targets(detail::Voice& v) noexcept
    {
        const detail::Channel& c = fChannels[v.ch];
        const int manager = zone(v.ch);
        const detail::Channel& g = fChannels[manager];
        const bool member = manager != v.ch;
        const double f = frequency(v.ch, v.n);
        if (f != 0) v.baseHz = f;
        if (f != 0) v.target = std::min(fRate * .47, f * std::pow(2.0, (c.bend * c.range + (member ? g.bend * g.range : 0)) / 12));
        const double y = c.y + (member ? g.y : 0), z = detail::unit((v.poly >= 0 ? v.poly : c.z) + (member ? g.z : 0));
        const double vol = c.vol * c.exp * (member ? g.vol * g.exp : 1);
        if (v.attack == 0) { v.y = y; v.z = z; v.v = vol; v.gain = v.vel; }
        v.toY = y; v.toZ = z; v.toV = vol;
    }

    void off(detail::Voice& v, const double lift) noexcept
    {
        targets(v);
        v.down = false; v.lift = lift; v.off = fFrame;
        v.pedal = fChannels[v.ch].damper || fChannels[zone(v.ch)].damper;
        // Freeze member expression on lift. A reused channel must not bend the tail.
    }

    void renderSpan(float* left, float* right, const uint32_t count) noexcept
    {
        using detail::unit;
        using detail::sine;
        const double rate = fRate, sm = fSm;
        const Patch& p = fP;
        std::fill(left, left + count, 0.0f);
        std::fill(right, right + count, 0.0f);
        const double airTo = std::max(0.0, fBreath), air0 = fAir;
        const double glide = 1 - std::exp(-3 / (rate * std::max(.0005, fGlideMs * .001)));
        for (int vi = 0; vi < fPolyphony; ++vi)
        {
            detail::Voice& v = fVoices[vi];
            if (! v.live) continue;
            double y = v.toY, z = v.toZ, vol = v.toV;
            if (v.down) { targets(v); y = v.toY; z = v.toZ; vol = v.toV; }
            const double speed = std::pow(2.0, (v.n - 60) / 57.0) / rate;
            const double d = std::exp(-3 * speed / p.decay), t = std::exp(-3 * speed / p.ring);
            const double k = std::exp(-speed / .033), rel = std::exp(-6 * (.57 + v.lift) / (rate * p.release));
            const double bend = v.glide ? glide : sm;
            double air = air0, active = fBreathActive;
            for (uint32_t i = 0; i < count; ++i)
            {
                v.hz += (v.target - v.hz) * bend;
                v.y += (y - v.y) * sm; v.z += (z - v.z) * sm; v.v += (vol - v.v) * sm; v.gain += (v.vel - v.gain) * sm;
                air += (airTo - air) * sm; active += ((fBreath < 0 ? 0 : 1) - active) * sm;
                const double f = v.hz / rate, press = v.z * p.press, lift = v.y * p.slide, wind = air * p.breath;
                const double energy = unit(.78 * press + .76 * wind);
                const double vel = 1 - p.velocity * (1 - v.gain);
                const double open = unit(.47 + .55 * lift + .29 * energy);
                const double key = unit((.46 / f - 1.3) / (p.ratio + 1));
                const double bodyIndex = p.body * (.20 + .66 * open + .7 * vel * (v.t + .48 * v.hit) + .35 * energy) * unit((.47 / f - 1) / 5);
                // Parallel phase-modulation pairs + a short struck, slightly stretched partial.
                const double core = sine(v.a + .159155 * bodyIndex * sine(v.m));
                const double edge = unit(.21 + .78 * open + .19 * energy) * p.bell;
                const double index = key * edge * (.25 + (1.02 * vel + 1.03 * vel * vel) * v.t + .59 * vel * v.hit + 1.15 * std::max(0.0, lift) + .86 * energy);
                const double tine = sine(v.a + .159155 * index * sine(v.h));
                const double bite = unit((.46 / f - 2) / 5) * p.strike * v.hit * vel;
                const double strike = bite * (.33 * sine(v.b) + .18 * sine(2 * v.a));
                const double body = core * .56 + tine * .44 + (.05 + .19 * open) * p.body * sine(2 * v.a) * unit(.46 / f - 2);
                const double floor_ = unit(p.sustain + .56 * energy + .14 * std::max(lift, 0.0));
                const double env = v.e + (1 - v.e) * floor_;
                v.attack += (1 - v.attack) * fFast;
                if (! v.down && ! v.pedal) v.gate *= rel;
                else v.gate += (1 - v.gate) * sm;
                const double amp = .168 * p.trim * v.level * std::sqrt(vel) * (.33 + .67 * vel) * v.attack * v.gate * v.v;
                const double control = (1 + .54 * press) * (1 + p.breath * (1.36 * air - .86 * active));
                const double sample = (body * env + strike) * amp * control * unit(.48 / f - 1);
                v.last = sample;
                left[i] += sample * (1 - v.pan);
                right[i] += sample * (1 + v.pan);
                v.a += f; v.a -= std::floor(v.a);
                v.m += f * 2; v.m -= std::floor(v.m);
                v.h += f * (p.ratio + p.stretch * .071) + .47 * p.stretch / rate; v.h -= std::floor(v.h);
                v.b += f * (3.003 + 3.78 * p.stretch); v.b -= std::floor(v.b);
                v.e *= d; v.t *= t; v.hit *= k;
                if (v.gate < .0001) { v.live = false; break; }
            }
            if (std::fabs(v.target - v.hz) < .01) v.glide = false;
        }
        float* const l = fDl.data();
        float* const r = fDr.data();
        const size_t len = fDl.size();
        for (uint32_t i = 0; i < count; ++i)
        {
            fAir += (airTo - fAir) * sm; fBreathActive += ((fBreath < 0 ? 0 : 1) - fBreathActive) * sm;
            double a = left[i] + fSteal, b = right[i] + fSteal;
            fSteal *= .94;
            const size_t w = fW;
            const double ph = fPhase;
            const double x = (w + len - rate * (.012 + .0024 * sine(ph))), y = (w + len - rate * (.015 + .0027 * sine(ph + .31)));
            const size_t ix = (size_t) x, iy = (size_t) y;
            const double cl = l[ix % len] * (1 - x + ix) + l[(ix + 1) % len] * (x - ix);
            const double cr = r[iy % len] * (1 - y + iy) + r[(iy + 1) % len] * (y - iy);
            fWetL += .31 * (r[(w + len - fTap1) % len] - fWetL);
            fWetR += .31 * (l[(w + len - fTap2) % len] - fWetR);
            l[w] = (float) (a + .56 * fWetL); r[w] = (float) (b + .51 * fWetR);
            const double t = p.tremolo * sine(ph * 11);
            a = (a + p.shimmer * .57 * cl + p.space * .77 * fWetL) * (1 + .44 * t) * fVolume;
            b = (b + p.shimmer * .57 * cr + p.space * .77 * fWetR) * (1 - .44 * t) * fVolume;
            left[i] = (float) (a / std::sqrt(1 + a * a));
            right[i] = (float) (b / std::sqrt(1 + b * b));
            fW = (w + 1) % len;
            fPhase += .39 / rate;
            if (fPhase >= 1) fPhase--;
        }
        fFrame += count;
    }
};

} // namespace clair

#endif // CLAIR_HPP_INCLUDED
