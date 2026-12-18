// 3D Delay — DSP core (no JUCE dependency, so it can be unit-tested on its own)
//
// Multi-tap delay: every repeat (tap) is placed at its own point in 3D space
// around the listener and rendered binaurally with a light-weight model:
//   * ITD  — interaural time difference (Woodworth spherical-head formula)
//   * Head shadow — Brown & Duda one-pole/one-zero filter per ear
//   * Pinna/elevation cue — moving notch, plus a darker shelf for sources behind
//   * Distance — inverse roll-off + extra air absorption
// Listener faces -Z, +X is right, +Y is up (same convention as Web Audio).
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sd
{
constexpr int   kMaxTaps    = 24;
constexpr float kMaxTapSec  = 4.0f;   // longest time between repeats
constexpr float kPi         = 3.14159265358979f;
constexpr int   kCtrlBlock  = 32;     // control-rate update interval (samples)
constexpr int   kLoopMax    = 32;     // longest loop of random hops

enum Pattern { Orbit, Spiral, PingPong, Swarm, Away, Overhead, Random, NumPatterns };

struct Params
{
    float timeMs  = 320.0f;  // time between repeats
    int   taps    = 6;       // number of repeats (2..12)
    float decay   = 0.72f;   // level ratio between successive repeats
    float mix     = 0.65f;
    float radius  = 2.5f;    // metres
    float speed   = 0.2f;    // revolutions per second (negative = reverse)
    float height  = 0.8f;    // metres
    float toneHz  = 7000.0f;
    int   pattern = Orbit;
    float glide   = 1.0f;    // 1 = smooth motion; lower = echoes jump once per repeat interval, gliding for (glide x interval)
    bool  loop    = false;   // Random pattern: repeat the last loopLen hops instead of new random ones
    int   loopLen = 8;       // 1..kLoopMax hops
    bool  flyOriginal = false;   // the original sound itself flies: no centred dry, plays at once from the first spot
    bool  echoesOnly  = false;   // no dry sound at all, whatever Mix says (echoes come after the delay time)
};

struct Vec3 { float x = 0, y = 0, z = 0; };

// Position of repeat i (0-based) of n, at motion phase (in revolutions).
inline Vec3 tapPosition (int i, int n, float phase, const Params& p)
{
    // Per-echo rates and phases for the Swarm pattern.
    const float q[6] { 1.0f + (float) ((i * 7) % 5) * 0.23f, 0.7f + (float) ((i * 3) % 4) * 0.21f,
                       0.9f + (float) ((i * 5) % 6) * 0.17f, (float) i * 2.1f, (float) i * 1.3f, (float) i * 0.7f };

    const float R = p.radius, H = p.height, tw = 2.0f * kPi * phase;
    const float u = n > 1 ? (float) i / (float) (n - 1) : 0.0f;
    Vec3 v;
    switch (p.pattern)
    {
        case Spiral: {
            const float a = (float) i * 1.05f + tw;
            v = { R * std::sin (a), H * (u * 2.0f - 1.0f) * 0.8f, -R * std::cos (a) };
        } break;
        case PingPong: {
            const float side = (i % 2) ? 1.0f : -1.0f;
            v = { side * R, H * 0.3f * std::sin (tw + (float) i),
                  -R * (1.0f - 2.0f * u) * 0.9f + std::sin (tw) * R * 0.4f };
        } break;
        case Swarm: {
            v = { R * std::sin (tw * q[0] + q[3]), H * std::sin (tw * q[1] + q[4]),
                  R * std::cos (tw * q[2] + q[5]) };
        } break;
        case Away: {
            const float a = (float) i * 2.4f + tw, r = R * (0.7f + (float) i * 0.75f * std::min (1.0f, 11.0f / (float) std::max (1, n - 1)));
            v = { r * std::sin (a), H * 0.25f * u, -r * std::cos (a) };
        } break;
        case Overhead: {
            const float a = kPi * u + tw;
            v = { R * 0.5f * std::sin ((float) i * 1.7f + tw), H * std::sin (a), -R * std::cos (a) };
        } break;
        default: {
            const float a = 2.0f * kPi * (float) i / (float) n + tw;
            v = { R * std::sin (a), H * 0.15f * std::sin (a * 2.0f), -R * std::cos (a) };
        }
    }
    return v;
}

struct OnePoleLP    // coefficient glides toward its target so cutoff changes never click
{
    float a = 0, aT = 0, z = 0, k = 0.004f;
    void set (float fc, float fs) { aT = std::exp (-2.0f * kPi * fc / fs); k = 1.0f - std::exp (-1.0f / (0.005f * fs)); }
    void snap() { a = aT; }
    float process (float x) { a += (aT - a) * k; z = x * (1.0f - a) + z * a; return z; }
};

struct FirstOrder   // direct form I: stays smooth while its coefficients move
{
    float b0 = 1, b1 = 0, a1 = 0, x1 = 0, y1 = 0;
    float process (float x) { const float y = b0 * x + b1 * x1 - a1 * y1; x1 = x; y1 = y; return y; }
};

struct Biquad       // RBJ cookbook, direct form I (tolerates coefficient changes)
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    float process (float x)
    {
        const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
    void norm (float B0, float B1, float B2, float A0, float A1, float A2)
    {
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }
    void peaking (float f, float fs, float q, float gainDb)
    {
        const float A = std::pow (10.0f, gainDb / 40.0f), w = 2.0f * kPi * f / fs;
        const float al = std::sin (w) / (2.0f * q), c = std::cos (w);
        norm (1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
    void highShelf (float f, float fs, float gainDb)
    {
        const float A = std::pow (10.0f, gainDb / 40.0f), w = 2.0f * kPi * f / fs;
        const float c = std::cos (w), al = std::sin (w) / 2.0f * std::sqrt (2.0f), sA = 2.0f * std::sqrt (A) * al;
        norm (A * ((A + 1) + (A - 1) * c + sA), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sA),
              (A + 1) - (A - 1) * c + sA, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sA);
    }
};

class SpatialDelay
{
public:
    // Read by the editor for the 3D view (written once per control block).
    struct TapView { std::atomic<float> x { 0 }, y { 0 }, z { 0 }, level { 0 }; };
    std::array<TapView, kMaxTaps> view;
    std::atomic<int> activeTaps { 6 };

    void setParams (const Params& p) { prm = p; }

    // The looped random flight, for saving with the host project: { steps, then for each
    // step and echo: angle, distance factor, height factor }. Empty if nothing was looped.
    // Safe to call from the message thread while audio runs.
    std::vector<float> exportLoop() const
    {
        std::vector<float> v;
        for (;;)
        {
            const int v1 = loopVer.load (std::memory_order_acquire);
            if (v1 & 1) continue;
            v.clear();
            const int n = loopN;
            if (n > 0)
            {
                v.push_back ((float) n);
                for (int k = 0; k < n; ++k)
                    for (const Spec& sp : loopSeq[(size_t) k]) { v.push_back (sp.a); v.push_back (sp.rf); v.push_back (sp.hf); }
            }
            if (loopVer.load (std::memory_order_acquire) == v1) return v;
        }
    }

    // Counts of loops fixed by switching Loop on (fresh) and of re-captures after a Loop Steps
    // change; the plug-in watches them to keep its loop history.
    std::atomic<int> freshCaptures { 0 }, resizeCaptures { 0 };

    // Where the loop starts ("the head"), set from the UI while looping:
    //  loopShiftReq: how many steps further back the looped part ends (0 = at the moment Loop
    //                was pressed); only for a loop just taken from the flight, up to loopShiftMax.
    //  loopStartReq: which of the looped steps is played first (0 = the oldest).
    // loopShiftNow / loopStartNow / loopShiftMax / loopLive report what is in use, for the UI.
    std::atomic<int> loopShiftReq { 0 }, loopStartReq { 0 };
    std::atomic<int> loopShiftNow { 0 }, loopStartNow { 0 }, loopShiftMax { 0 };
    std::atomic<bool> loopLive { false };

    // Restores a saved loop; it takes effect on the audio thread at the next update.
    void importLoop (const std::vector<float>& v)
    {
        if (v.empty()) return;
        const int n = std::clamp ((int) v[0], 0, kLoopMax);
        if ((int) v.size() < 1 + n * kMaxTaps * 3) return;
        size_t o = 1;
        for (int k = 0; k < n; ++k)
            for (Spec& sp : pendingSeq[(size_t) k]) { sp.a = v[o++]; sp.rf = v[o++]; sp.hf = v[o++]; }
        pendingN = n;
        pending.store (true, std::memory_order_release);
    }

    void prepare (double sampleRate)
    {
        fs = (float) sampleRate;
        // Longest echo = 4 s x 24 repeats = 96 s (about 18 MB at 48 kHz).
        size = (int) (fs * kMaxTapSec * (float) kMaxTaps) + 8;
        buf.assign ((size_t) size, 0.0f);
        w = 0;
        for (auto& t : taps) t = Tap();
        targetT = targetTimeSamples();
        xfStep = 1.0f / (0.040f * fs);
        slew = 1.0 - std::exp (-1.0 / (0.05 * fs));
        jumpSamples = 0.2 * fs;
        mixS  = prm.mix;
        flyNow = prm.flyOriginal;
        killS = (prm.flyOriginal || prm.echoesOnly) ? 1.0f : 0.0f;
        directS = prm.flyOriginal ? 1.0f : 0.0f;
        ctrl  = 0; phase = 0; hopClock = 0;
        for (int i = 0; i < kMaxTaps; ++i)
        {
            const Vec3 p0 = prm.pattern == Random ? specPoint (randomSpec()) : tapPosition (i, std::clamp (prm.taps, 2, kMaxTaps), 0.0f, prm);
            hops[(size_t) i] = { p0, p0 };
            lastPos[(size_t) i] = p0;
        }
        gs = 1.0f - std::exp (-1.0f / (0.010f * fs));   // gain smoothing
        ds = 1.0f - std::exp (-1.0f / (0.005f * fs));   // ITD / shadow smoothing
        es = 1.0f - std::exp (-1.0f / (0.002f * fs));   // vanish/reappear envelope smoothing
        envRate = 1.0f / (0.008f * fs);
        kb = 2.0f * fs / (2.0f * 343.0f / 0.0875f);       // bilinear K / head corner (2c/a)
        invA0 = 1.0f / (1.0f + kb);
        updateControl();
        for (auto& t : taps)
        {
            t.gain = t.gainT; t.dL = t.dLT; t.dR = t.dRT; t.tone.snap();
            t.d = t.dB = (double) targetT * (double) (&t - taps.data() + (prm.flyOriginal ? 0 : 1)); t.xf = 1.0f;
            t.alL = t.alLT; t.alR = t.alRT; t.ildL = t.ildLT; t.ildR = t.ildRT;
        }
    }

    // In-place stereo processing. Input is summed to mono for the echoes; dry stays stereo.
    void process (float* L, float* R, int n)
    {
        for (int s = 0; s < n; ++s)
        {
            if (ctrl-- <= 0) { updateControl(); ctrl = kCtrlBlock - 1; }

            const float inL = L[s], inR = R[s];
            buf[(size_t) w] = 0.5f * (inL + inR);
            mixS  += (prm.mix - mixS) * gs;
            killS += ((flyNow || prm.echoesOnly ? 1.0f : 0.0f) - killS) * gs;   // dry off (smoothly)
            directS += ((flyNow ? 1.0f : 0.0f) - directS) * gs;                // tap 0 = the original, not scaled by Mix
            // dry: 75 % at Mix 50 %, gone at 100 % (echoes only, e.g. on a return track)
            const float dryG = (1.0f - mixS * mixS) * (1.0f - killS), wetG = 1.2f * mixS;
            float dl = 0, dr = 0;


            float wl = 0, wr = 0;
            for (int i = 0; i < kMaxTaps; ++i)
            {
                Tap& t = taps[(size_t) i];
                t.gain += (t.gainT - t.gain) * gs;
                const double tgt = (double) targetT * (double) (i + (flyNow ? 0 : 1));   // flying original: tap 0 has no delay
                if (t.gainT == 0.0f && t.gain < 1.0e-6f) { t.d = t.dB = tgt; t.xf = 1.0f; continue; }

                // Delay-time changes: small ones glide this echo's read point like tape (pitch
                // bends by at most 10 %, never a gap or a cancelling crossfade); jumps of more
                // than 200 ms crossfade to the new point over 40 ms.
                float x;
                if (t.xf < 1.0f)
                {
                    t.xf = std::min (1.0f, t.xf + xfStep);
                    const float h = t.xf * kPi * 0.5f;
                    x = read ((double) w - t.d) * std::cos (h) + read ((double) w - t.dB) * std::sin (h);
                    if (t.xf >= 1.0f) t.d = t.dB;
                }
                else
                {
                    const double diff = tgt - t.d;
                    if (std::abs (diff) > jumpSamples || (t.forceXf && std::abs (diff) > 0.5)) { t.dB = tgt; t.xf = 0.0f; t.forceXf = false; }
                    else t.d += std::clamp (diff * slew, -kMaxRate, kMaxRate);
                    x = read ((double) w - t.d);
                }
                t.env += std::clamp ((t.envT - t.env) * es, -envRate, envRate);   // never faster than 8 ms
                x *= t.gain * t.env;

                x = t.rear.process (t.pinna.process (t.tone.process (x)));
                t.peak = std::max (t.peak, std::abs (x));

                t.ear[t.ew] = x;
                t.dL += (t.dLT - t.dL) * ds;
                t.dR += (t.dRT - t.dR) * ds;
                const float l = t.earRead (t.dL), r = t.earRead (t.dR);
                t.ew = (t.ew + 1) & (Tap::kEar - 1);

                t.alL  += (t.alLT - t.alL) * ds;   t.alR  += (t.alRT - t.alR) * ds;
                t.ildL += (t.ildLT - t.ildL) * ds; t.ildR += (t.ildRT - t.ildR) * ds;
                setShadow (t.shL, t.alL);
                setShadow (t.shR, t.alR);
                const float yl = t.shL.process (l) * t.ildL, yr = t.shR.process (r) * t.ildR;
                if (i == 0)
                {
                    dl += yl * directS; dr += yr * directS;
                    wl += yl * (1.0f - directS); wr += yr * (1.0f - directS);
                }
                else { wl += yl; wr += yr; }
            }
            if (++w == size) w = 0;

            L[s] = inL * dryG + wl * wetG + dl;
            R[s] = inR * dryG + wr * wetG + dr;
        }
    }

    double tailSeconds() const { return prm.timeMs * 0.001 * prm.taps + 0.5; }

private:
    struct Tap
    {
        static constexpr int kEar = 256;  // > max ITD at 192 kHz
        float gain = 0, gainT = 0, peak = 0;
        OnePoleLP tone;
        Biquad pinna, rear;
        FirstOrder shL, shR;
        float ildL = 1, ildR = 1, ildLT = 1, ildRT = 1;
        float env = 1, envT = 1;   // vanish/reappear envelope
        int side = 1;
        float alL = 1, alR = 1, alLT = 1, alRT = 1;   // head-shadow alpha per ear
        std::array<float, kEar> ear {};
        int ew = 0;
        float dL = 0, dR = 0, dLT = 0, dRT = 0;
        double d = 0, dB = 0;   // this echo's delay in samples, and crossfade target
        float xf = 1;
        bool forceXf = false;
        float earRead (float d) const
        {
            float pos = (float) ew - d;
            if (pos < 0) pos += (float) kEar;
            const int i0 = (int) pos;
            const float fr = pos - (float) i0;
            const float a = ear[(size_t) (i0 & (kEar - 1))], b = ear[(size_t) ((i0 + 1) & (kEar - 1))];
            return a + (b - a) * fr;
        }
    };

    // Linear-interpolated read; double because the buffer can exceed float precision.
    float read (double pos) const
    {
        if (pos < 0) pos += (double) size;
        int i0 = (int) pos;
        const float fr = (float) (pos - (double) i0);
        if (i0 >= size) i0 -= size;              // rounding can land exactly on the end
        const int i1 = i0 + 1 < size ? i0 + 1 : 0;
        const float a = buf[(size_t) i0], b = buf[(size_t) i1];
        return a + (b - a) * fr;
    }

    float targetTimeSamples() const
    {
        return std::clamp (prm.timeMs * 0.001f, 0.005f, kMaxTapSec) * fs;
    }

    // Brown & Duda head shadow: alpha for incidence angle theta (rad) to the ear axis
    // (2 = facing the ear, 0.1 = shadowed), and the matching bilinear filter.
    static float shadowAlpha (float theta)
    {
        constexpr float aMin = 0.1f, thMin = 150.0f * kPi / 180.0f;
        return (1.0f + aMin / 2.0f) + (1.0f - aMin / 2.0f) * std::cos (theta / thMin * kPi);
    }
    void setShadow (FirstOrder& f, float alpha) const
    {
        f.b0 = (1.0f + alpha * kb) * invA0;
        f.b1 = (1.0f - alpha * kb) * invA0;
        f.a1 = (1.0f - kb) * invA0;
    }

    void updateControl()
    {
        targetT = targetTimeSamples();
        phase += prm.speed * (float) kCtrlBlock / fs;
        phase -= std::floor (phase);

        if (prm.flyOriginal != flyNow)   // every echo moves by one delay time: crossfade, don't glide
            for (auto& t : taps) t.forceXf = true;
        flyNow = prm.flyOriginal;
        const int n = std::clamp (prm.taps + (flyNow ? 1 : 0), 2, kMaxTaps);   // flying original adds itself in front
        activeTaps.store (n);

        // Hops: once per repeat interval every echo picks its next spot -- a random one for
        // the Random pattern, otherwise the point the pattern reaches by the next hop.
        // Glide 100 %: echoes move smoothly (patterns continuously, Random glides across the
        // interval). Below 100 %: the echo fades out where it is, moves while silent and fades
        // back in at the new spot; the whole vanish-and-return takes glide x interval (at least 150 ms,
        // or the whole interval if that is shorter).
        const float hopPeriod = targetT / fs;
        const float glide = std::clamp (prm.glide, 0.0f, 1.0f);
        const bool continuous = prm.pattern != Random && glide >= 0.999f, warp = glide < 0.999f;
        if (warp && ! wasWarp)   // entering vanish mode: start a fresh cycle from full volume
        {
            hopClock = 0;
            for (int i = 0; i < kMaxTaps; ++i) hops[(size_t) i] = { lastPos[(size_t) i], lastPos[(size_t) i] };
        }
        wasWarp = warp;

        // Loop: every random hop is remembered (the last kLoopMax). Switching Loop on takes the
        // last loopLen hops -- the flight just seen in the 3D view, ending with the spots shown
        // now -- and replays them in order, over and over, instead of new random spots.
        if (pending.exchange (false, std::memory_order_acq_rel))   // a loop restored from the project or the history
        {
            base = pendingSeq; live = false; curShift = curStart = 0;
            loopShiftReq.store (0); loopStartReq.store (0);
            applyStart (std::max (1, pendingN));
            if (pendingN <= 0) loopN = 0;
            holdImported = true; holdTicks = 0;   // don't capture over it while Loop / Loop Steps catch up
        }
        const int L = std::clamp (prm.loopLen, 1, kLoopMax);
        if (holdImported)
        {
            // the imported loop is adopted once Loop is on with its length; give the
            // parameters half a second to arrive, after that behave normally again
            if ((prm.loop && L == loopN) || ++holdTicks > (int) (0.5f * fs / (float) kCtrlBlock)) holdImported = false;
        }
        else if (prm.loop && (! wasLoop || L != lastLoopLen)) captureLoop (L, ! wasLoop);
        else if (prm.loop && loopN > 0)   // the head moved from the UI
        {
            const int sh = std::clamp (loopShiftReq.load (std::memory_order_relaxed), 0, live ? std::max (0, hCount - loopN) : 0);
            const int st = ((loopStartReq.load (std::memory_order_relaxed) % loopN) + loopN) % loopN;
            if (sh != curShift || st != curStart)
            {
                const bool newBase = sh != curShift;
                curShift = sh; curStart = st;
                if (newBase) fillBase (loopN);
                applyStart (loopN);
                resizeCaptures.fetch_add (1, std::memory_order_release);   // updates its history entry
            }
        }
        wasLoop = prm.loop; lastLoopLen = L;
        const bool looping = prm.loop && loopN > 0;

        hopClock += (float) kCtrlBlock / fs;
        if (hopClock >= hopPeriod)
        {
            hopClock = std::fmod (hopClock, hopPeriod);
            const float nextPhase = phase + prm.speed * hopPeriod;
            for (int i = 0; i < kMaxTaps; ++i)
            {
                Vec3 to;
                if (prm.pattern != Random) to = tapPosition (i, n, nextPhase, prm);
                else if (looping)          to = specPoint (loopSeq[(size_t) loopPos][(size_t) i]);
                else                     { const Spec sp = randomSpec(); hist[(size_t) hIdx][(size_t) i] = sp; to = specPoint (sp); }
                hops[(size_t) i] = { lastPos[(size_t) i], to };
            }
            if (prm.pattern == Random)
            {
                if (looping) loopPos = (loopPos + 1) % loopN;
                else { hIdx = (hIdx + 1) % kLoopMax; hCount = std::min (kLoopMax, hCount + 1); }
            }
        }
        hopT = std::min (1.0f, hopClock / (warp ? std::max (glide * hopPeriod, std::min (0.15f, hopPeriod)) : hopPeriod));
        // Envelope: smooth fade out 0-45 %, brief silence (moves at 50 %), smooth fade in 55-100 %.
        auto smoother = [] (float u) { return u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f); };
        const float h = hopT;
        const float env = ! warp || h >= 1.0f ? 1.0f
                        : h < 0.45f ? 1.0f - smoother (h / 0.45f)
                        : h < 0.55f ? 0.0f
                        : smoother ((h - 0.55f) / 0.45f);
        const int side = warp && h < 0.5f ? 0 : 1;
        const float nyq = 0.45f * fs;

        for (int i = 0; i < kMaxTaps; ++i)
        {
            Tap& t = taps[(size_t) i];
            TapView& vw = view[(size_t) i];
            vw.level.store (t.peak);
            t.peak = 0;
            if (i >= n) { t.gainT = 0; continue; }

            const Hop& hp = hops[(size_t) i];
            const Vec3 p = continuous ? tapPosition (i, n, phase, prm)
                         : warp       ? (side ? hp.to : hp.from)
                                      : hp.at (hopT);
            t.envT = env;
            lastPos[(size_t) i] = p;
            const float d = std::max (0.3f, std::sqrt (p.x * p.x + p.y * p.y + p.z * p.z));
            vw.x.store (p.x); vw.y.store (p.y); vw.z.store (p.z);

            const float distGain = 1.0f / (1.0f + 0.6f * (std::max (d, 1.0f) - 1.0f));
            const int echo = flyNow ? i - 1 : i;   // 0 = first echo; -1 = the flying original
            t.gainT = (echo < 0 ? 1.0f : std::pow (prm.decay, (float) echo) * 0.9f) * distGain;

            // While vanishing the echo also darkens, as if drifting away, and brightens as it returns.
            const float fc = (echo < 0 ? nyq : prm.toneHz * std::pow (0.84f, (float) echo)) / (1.0f + 0.05f * std::max (0.0f, d - 1.0f)) * (0.3f + 0.7f * t.envT);
            t.tone.set (std::clamp (fc, 200.0f, nyq), fs);

            // Elevation: notch moves up as the source rises; sources behind get darker.
            const float el = std::asin (std::clamp (p.y / d, -1.0f, 1.0f));
            t.pinna.peaking (std::min (7500.0f + 4000.0f * el / (kPi / 2.0f), nyq), fs, 1.5f, -8.0f);
            const float behind = std::max (0.0f, p.z / d);
            t.rear.highShelf (std::min (3500.0f, nyq), fs, -7.0f * behind + 3.0f * std::max (0.0f, std::sin (el)));

            // Lateral position: ITD + head shadow + mild broadband level difference.
            const float sx = std::clamp (p.x / d, -1.0f, 1.0f);
            const float lat = std::asin (sx);
            const float itd = 0.0875f / 343.0f * (lat + std::sin (lat)) * fs;   // samples, + = right leads
            t.dLT = std::max (0.0f, itd);
            t.dRT = std::max (0.0f, -itd);
            t.alRT  = shadowAlpha (std::acos (sx));
            t.alLT  = shadowAlpha (std::acos (-sx));
            t.ildLT = 1.0f - 0.25f * std::max (0.0f, sx);
            t.ildRT = 1.0f - 0.25f * std::max (0.0f, -sx);

            if (side != t.side && t.env < 1.0e-4f)   // moved while silent: jump straight to the new spot's cues
            {
                t.dL = t.dLT; t.dR = t.dRT; t.alL = t.alLT; t.alR = t.alRT;
                t.ildL = t.ildLT; t.ildR = t.ildRT; t.gain = t.gainT;
            }
            t.side = side;
        }
    }

    struct Hop
    {
        Vec3 from, to;
        Vec3 at (float t) const
        {
            const float e = t * t * (3.0f - 2.0f * t);   // smoothstep
            return { from.x + (to.x - from.x) * e, from.y + (to.y - from.y) * e, from.z + (to.z - from.z) * e };
        }
    };

    float rnd()   // xorshift32, uniform in [0, 1)
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (float) (rng >> 8) * (1.0f / 16777216.0f);
    }

    // A random spot, stored as angle + distance and height factors so a looped flight keeps its
    // shape when Spread or Height change: uniform direction, 50-100 % of Spread, +-Height.
    struct Spec { float a = 0, rf = 1, hf = 0; };
    using HopSpecs = std::array<Spec, kMaxTaps>;
    Spec randomSpec() { Spec sp; sp.a = rnd() * 2.0f * kPi; sp.rf = 0.5f + 0.5f * rnd(); sp.hf = rnd() * 2.0f - 1.0f; return sp; }
    Vec3 specPoint (const Spec& sp) const
    {
        const float r = std::max (0.6f, prm.radius * sp.rf);
        return { r * std::sin (sp.a), prm.height * sp.hf, -r * std::cos (sp.a) };
    }

    // The looped part of the flight: the L hops ending curShift hops before Loop was pressed,
    // oldest first (new random spots fill in when not enough has been flown yet).
    void fillBase (int L)
    {
        const int have = std::clamp (hCount - curShift, 0, L);
        for (int k = 0; k < L; ++k)
        {
            if (k < have) base[(size_t) k] = hist[(size_t) ((hIdx - curShift - have + k + 2 * kLoopMax) % kLoopMax)];
            else for (Spec& sp : base[(size_t) k]) sp = randomSpec();
        }
    }
    // Plays the looped part from step curStart; the next hop goes to that step.
    void applyStart (int L)
    {
        loopVer.fetch_add (1, std::memory_order_acq_rel);
        for (int k = 0; k < L; ++k) loopSeq[(size_t) k] = base[(size_t) ((k + curStart) % L)];
        loopN = L;
        loopVer.fetch_add (1, std::memory_order_acq_rel);
        loopPos = 0;
        loopShiftNow.store (curShift); loopStartNow.store (curStart);
        loopShiftMax.store (live ? std::max (0, hCount - L) : 0); loopLive.store (live);
    }
    void captureLoop (int L, bool fresh)
    {
        if (fresh || ! live) { curShift = 0; curStart = 0; loopShiftReq.store (0); loopStartReq.store (0); }
        live = true;
        curShift = std::clamp (curShift, 0, std::max (0, hCount - L));
        curStart = std::min (curStart, L - 1);
        loopShiftReq.store (curShift); loopStartReq.store (curStart);
        fillBase (L);
        applyStart (L);
        (fresh ? freshCaptures : resizeCaptures).fetch_add (1, std::memory_order_release);   // tells the plug-in to update its history
    }

    std::array<HopSpecs, kLoopMax> hist {}, loopSeq {}, pendingSeq {}, base {};
    int curShift = 0, curStart = 0;
    bool live = false;
    int hIdx = 0, hCount = 0, loopN = 0, loopPos = 0, lastLoopLen = 0, pendingN = 0;
    bool wasLoop = false, holdImported = false;
    int holdTicks = 0;
    std::atomic<int> loopVer { 0 };
    std::atomic<bool> pending { false };

    std::array<Hop, kMaxTaps> hops;
    std::array<Vec3, kMaxTaps> lastPos {};
    float hopClock = 0, hopT = 1;
    bool wasWarp = false;
    uint32_t rng = 0x9e3779b9u;

    Params prm;
    std::vector<float> buf;
    int size = 1, w = 0, ctrl = 0;
    bool flyNow = false;
    float killS = 0, directS = 0;
    float fs = 48000, xfStep = 0.001f, targetT = 0, mixS = 0, phase = 0, gs = 0, ds = 0, es = 0, envRate = 0.003f, kb = 1, invA0 = 0.5f;
    double slew = 0.0004, jumpSamples = 9600;
    static constexpr double kMaxRate = 0.1;   // max read-point speed while gliding (10 % pitch bend)
    std::array<Tap, kMaxTaps> taps;
};
} // namespace sd
