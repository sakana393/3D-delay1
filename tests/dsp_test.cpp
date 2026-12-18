// Standalone check of the DSP core: g++ -O2 -std=c++17 -I../Source dsp_test.cpp -o dsp_test
#include "SpatialDelayDSP.h"
#include <chrono>
#include <cstdio>
#include <cstdint>
#if defined(__SSE__)
#include <xmmintrin.h>
#endif

static void writeWav (const char* path, const std::vector<float>& L, const std::vector<float>& R, int sr)
{
    FILE* f = std::fopen (path, "wb");
    if (! f) return;
    const uint32_t n = (uint32_t) L.size(), data = n * 4;
    auto u32 = [&] (uint32_t v) { std::fwrite (&v, 4, 1, f); };
    auto u16 = [&] (uint16_t v) { std::fwrite (&v, 2, 1, f); };
    std::fwrite ("RIFF", 1, 4, f); u32 (36 + data); std::fwrite ("WAVEfmt ", 1, 8, f);
    u32 (16); u16 (1); u16 (2); u32 ((uint32_t) sr); u32 ((uint32_t) sr * 4); u16 (4); u16 (16);
    std::fwrite ("data", 1, 4, f); u32 (data);
    for (uint32_t i = 0; i < n; ++i)
        for (float v : { L[i], R[i] }) { int16_t s = (int16_t) std::clamp (v * 32767.0f, -32768.0f, 32767.0f); std::fwrite (&s, 2, 1, f); }
    std::fclose (f);
}

int main()
{
#if defined(__SSE__)
    _mm_setcsr (_mm_getcsr() | 0x8040);  // flush denormals to zero, as the plugin does (ScopedNoDenormals)
#endif
    const int sr = 48000;
    int fails = 0;

    // 1) Ping-pong, no motion: repeat 1 is on the left, repeat 2 on the right.
    {
        sd::SpatialDelay d;
        sd::Params p; p.pattern = sd::PingPong; p.speed = 0; p.timeMs = 250; p.taps = 4; p.mix = 1; p.height = 0;
        d.setParams (p); d.prepare (sr);
        std::vector<float> L (sr * 2, 0), R (sr * 2, 0);
        L[0] = R[0] = 1.0f;
        d.process (L.data(), R.data(), (int) L.size());
        auto energy = [&] (const std::vector<float>& x, int a, int b) { double e = 0; for (int i = a; i < b; ++i) e += x[i] * x[i]; return e; };
        auto onset = [&] (const std::vector<float>& x, int a, int b) { for (int i = a; i < b; ++i) if (std::abs (x[i]) > 1e-3f) return i; return -1; };
        const int t1 = sr / 4, t2 = sr / 2, win = 4000;
        double l1 = energy (L, t1 - 50, t1 + win), r1 = energy (R, t1 - 50, t1 + win);
        double l2 = energy (L, t2 - 50, t2 + win), r2 = energy (R, t2 - 50, t2 + win);
        int ol1 = onset (L, t1 - 50, t1 + win), or1 = onset (R, t1 - 50, t1 + win);
        std::printf ("repeat1 L/R energy %.3f / %.3f  onset L %d R %d (samples)\n", l1, r1, ol1, or1);
        std::printf ("repeat2 L/R energy %.3f / %.3f\n", l2, r2);
        if (! (l1 > r1 * 1.5 && ol1 < or1)) { std::puts ("FAIL: repeat 1 not on the left"); ++fails; }
        if (! (r2 > l2 * 1.5)) { std::puts ("FAIL: repeat 2 not on the right"); ++fails; }
        if (energy (L, t2 + win, t2 + t1 - 100) > 1e-3) { std::puts ("FAIL: leakage between repeats"); ++fails; }
    }

    // 2) Stability + CPU: 12 taps, swarm, noise bursts, 10 s.
    {
        sd::SpatialDelay d;
        sd::Params p; p.pattern = sd::Swarm; p.taps = 24; p.speed = 0.8f; p.decay = 0.95f; p.timeMs = 140;
        d.setParams (p); d.prepare (sr);
        const int n = sr * 10, blk = 256;
        std::vector<float> L (n), R (n);
        uint32_t seed = 1;
        for (int i = 0; i < n; ++i) { seed = seed * 1664525u + 1013904223u; float v = (i % sr) < 2000 ? ((seed >> 9) / 4194304.0f - 1.0f) * 0.5f : 0.0f; L[i] = R[i] = v; }
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < n; i += blk)
        {
            if (i == n / 2) { p.timeMs = 600; p.taps = 5; p.pattern = sd::Overhead; d.setParams (p); }
            d.process (L.data() + i, R.data() + i, std::min (blk, n - i));
        }
        double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
        float peak = 0; bool finite = true;
        for (int i = 0; i < n; ++i) { peak = std::max ({ peak, std::abs (L[i]), std::abs (R[i]) }); finite &= std::isfinite (L[i]) && std::isfinite (R[i]); }
        std::printf ("10 s of 24-tap swarm processed in %.1f ms (%.2f%% of real time), peak %.2f\n", ms, ms / 100.0, peak);
        if (! finite || peak > 4) { std::puts ("FAIL: unstable output"); ++fails; }
    }

    // 1b) Longest setting: 24 repeats, 4 s apart -> last echo lands at 96 s.
    {
        sd::SpatialDelay d;
        sd::Params p; p.taps = 24; p.timeMs = 4000; p.decay = 0.95f; p.mix = 1; p.speed = 0;
        d.setParams (p); d.prepare (sr);
        const int n = sr * 97;
        std::vector<float> L (n, 0), R (n, 0);
        L[0] = R[0] = 1.0f;
        d.process (L.data(), R.data(), n);
        int found = 0;
        for (int k = 1; k <= 24; ++k)
        {
            const int at = k * 4 * sr;
            float e = 0;
            for (int i = at - 10; i < at + 400; ++i) e = std::max (e, std::abs (L[i]) + std::abs (R[i]));
            if (e > 1e-4f) ++found;
        }
        float stray = 0;
        for (int i = 4 * sr + 2000; i < 8 * sr - 10; ++i) stray = std::max (stray, std::abs (L[i]));
        std::printf ("24 repeats at 4 s: %d/24 echoes found, stray level between echoes %.6f\n", found, stray);
        if (found != 24 || stray > 1e-4f) { std::puts ("FAIL: long-delay echoes missing or misplaced"); ++fails; }
    }

    // 1c) Mix: 0 % = dry only, 50 % = dry at 75 %, 100 % = echoes only (no dry at all).
    for (auto [mix, wantDry] : { std::pair<float, float> { 0.0f, 1.0f }, { 0.5f, 0.75f }, { 1.0f, 0.0f } })
    {
        sd::SpatialDelay d;
        sd::Params p; p.mix = mix; p.timeMs = 500;
        d.setParams (p); d.prepare (sr);
        const int n = sr / 4;   // shorter than the first echo: only the dry signal can be heard
        std::vector<float> L (n), R (n);
        for (int i = 0; i < n; ++i) L[i] = R[i] = 0.5f * std::sin (2.0f * sd::kPi * 440.0f * (float) i / (float) sr);
        d.process (L.data(), R.data(), n);
        float pk = 0;
        for (int i = n / 2; i < n; ++i) pk = std::max (pk, std::abs (L[i]));
        std::printf ("mix %.0f%%: dry level %.3f (want %.2f)\n", mix * 100, pk / 0.5f, wantDry);
        if (std::abs (pk / 0.5f - wantDry) > 0.01f) { std::puts ("FAIL: mix curve"); ++fails; }
    }

    // 1d) Echoes only: no dry at any Mix. Fly original: no centred dry, but the sound plays at
    //     once from the first spot (left in ping-pong), then the echoes follow as usual.
    {
        auto run = [&] (bool fly, bool echoesOnly, std::vector<float>& L, std::vector<float>& R)
        {
            sd::SpatialDelay d;
            sd::Params p; p.pattern = sd::PingPong; p.speed = 0; p.height = 0; p.timeMs = 250; p.taps = 4; p.mix = 0.5f;
            p.flyOriginal = fly; p.echoesOnly = echoesOnly;
            d.setParams (p); d.prepare (sr);
            L.assign ((size_t) sr, 0.0f); R.assign ((size_t) sr, 0.0f);
            L[0] = R[0] = 1.0f;
            d.process (L.data(), R.data(), (int) L.size());
        };
        auto energy = [] (const std::vector<float>& x, int a, int b) { double e = 0; for (int i = a; i < b; ++i) e += x[(size_t) i] * x[(size_t) i]; return e; };
        std::vector<float> L, R;
        run (false, true, L, R);
        const double eo0 = energy (L, 0, 2000) + energy (R, 0, 2000), eo1 = energy (L, sr / 4 - 50, sr / 4 + 4000) + energy (R, sr / 4 - 50, sr / 4 + 4000);
        run (true, false, L, R);
        const double fl0 = energy (L, 0, 2000), fr0 = energy (R, 0, 2000);
        const double f1L = energy (L, sr / 4 - 50, sr / 4 + 4000), f1R = energy (R, sr / 4 - 50, sr / 4 + 4000);
        std::printf ("echoes only: at once %.4f, first echo %.3f | fly original: at once L %.3f R %.3f (left), after 250 ms L %.3f R %.3f (right)\n",
                     eo0, eo1, fl0, fr0, f1L, f1R);
        if (eo0 > 1e-4 || eo1 < 0.01 || ! (fl0 > fr0 * 1.5 && fl0 > 0.05) || ! (f1R > f1L * 1.5))
        { std::puts ("FAIL: fly original / echoes only"); ++fails; }
    }

    // 2b) Random pattern: each repeat interval the echoes move to new, varied spots.
    {
        sd::SpatialDelay d;
        sd::Params p; p.pattern = sd::Random; p.taps = 8; p.timeMs = 200; p.glide = 0; p.radius = 2.5f; p.height = 1.5f;
        d.setParams (p); d.prepare (sr);
        std::vector<float> L (sr / 10, 0), R (sr / 10, 0);
        int moves = 0, leftCount = 0, rightCount = 0, upCount = 0, downCount = 0;
        float prevX = 0, prevZ = 0, maxD = 0, minD = 99;
        for (int hop = 0; hop < 40; ++hop)
        {
            for (int k = 0; k < 2; ++k) d.process (L.data(), R.data(), (int) L.size());   // 200 ms = one interval
            const float x = d.view[0].x.load(), y = d.view[0].y.load(), z = d.view[0].z.load();
            if (std::abs (x - prevX) + std::abs (z - prevZ) > 0.05f) ++moves;
            prevX = x; prevZ = z;
            (x < 0 ? leftCount : rightCount)++;
            (y < 0 ? downCount : upCount)++;
            const float dd = std::sqrt (x * x + y * y + z * z);
            maxD = std::max (maxD, dd); minD = std::min (minD, dd);
        }
        std::printf ("random: moved %d/40 intervals, left %d right %d, up %d down %d, distance %.2f-%.2f m\n",
                     moves, leftCount, rightCount, upCount, downCount, minD, maxD);
        if (moves < 36 || leftCount < 8 || rightCount < 8 || upCount < 8 || downCount < 8 || minD < 0.59f || maxD > 3.5f)
        { std::puts ("FAIL: random positions not spread as expected"); ++fails; }
    }

    // 2c) No clicks when random echoes jump (sustained sine, glide 0).
    {
        sd::SpatialDelay d;
        sd::Params p; p.pattern = sd::Random; p.glide = 0; p.taps = 8; p.timeMs = 150; p.height = 1.8f; p.radius = 2.8f;
        d.setParams (p); d.prepare (sr);
        const int n = sr * 6;
        std::vector<float> L (n), R (n);
        for (int i = 0; i < n; ++i) L[i] = R[i] = 0.3f * std::sin (2.0f * sd::kPi * 220.0f * (float) i / (float) sr)
                                             * std::min (1.0f, (float) i / (0.1f * (float) sr));   // soft start: its echoes are not clicks
        d.process (L.data(), R.data(), n);
        float pk = 0, d2 = 0;
        for (int i = sr; i < n - 1; ++i)
            for (auto* x : { &L, &R })
            { pk = std::max (pk, std::abs ((*x)[i])); d2 = std::max (d2, std::abs ((*x)[i + 1] - 2 * (*x)[i] + (*x)[i - 1])); }
        const float smooth = pk * std::pow (2.0f * sd::kPi * 220.0f / (float) sr, 2.0f);
        std::printf ("random jumps on a sine: roughness %.1fx a clean sine\n", d2 / smooth);
        if (d2 / smooth > 4.0f) { std::puts ("FAIL: clicks when echoes jump"); ++fails; }
    }

    // 2d) Glide on a normal pattern: 100 % = continuous orbit, 0 % = holds, then jumps once per interval.
    {
        auto track = [&] (float glide, std::vector<float>& xs)
        {
            sd::SpatialDelay d;
            sd::Params p; p.pattern = sd::Orbit; p.taps = 6; p.timeMs = 250; p.speed = 0.4f; p.glide = glide;
            d.setParams (p); d.prepare (sr);
            std::vector<float> L (480, 0), R (480, 0);           // 10 ms steps
            for (int k = 0; k < 200; ++k) { d.process (L.data(), R.data(), 480); xs.push_back (d.view[0].x.load()); }
        };
        std::vector<float> smooth, stepped;
        track (1.0f, smooth);
        track (0.0f, stepped);
        int smoothStill = 0, steppedStill = 0, steppedJumps = 0;
        for (size_t k = 1; k < smooth.size(); ++k)
        {
            smoothStill  += std::abs (smooth[k] - smooth[k - 1]) < 1e-4f;
            const float dx = std::abs (stepped[k] - stepped[k - 1]);
            steppedStill += dx < 1e-4f;
            steppedJumps += dx > 0.1f;
        }
        float spanS = 0; for (float x : stepped) spanS = std::max (spanS, std::abs (x));
        std::printf ("orbit glide 100%%: %d/199 still steps; glide 0%%: %d still, %d jumps, reaches |x| %.2f m\n",
                     smoothStill, steppedStill, steppedJumps, spanS);
        if (smoothStill > 2 || steppedStill < 150 || steppedJumps < 5 || spanS < 2.0f)
        { std::puts ("FAIL: glide on orbit does not behave as expected"); ++fails; }

        // and no clicks while the stepped orbit jumps
        sd::SpatialDelay d;
        sd::Params p; p.pattern = sd::Orbit; p.taps = 8; p.timeMs = 150; p.speed = 0.6f; p.glide = 0;
        d.setParams (p); d.prepare (sr);
        const int n = sr * 4;
        std::vector<float> L (n), R (n);
        for (int i = 0; i < n; ++i) L[i] = R[i] = 0.3f * std::sin (2.0f * sd::kPi * 220.0f * (float) i / (float) sr)
                                             * std::min (1.0f, (float) i / (0.1f * (float) sr));   // soft start: its echoes are not clicks
        d.process (L.data(), R.data(), n);
        float pk = 0, d2 = 0;
        for (int i = sr; i < n - 1; ++i)
            for (auto* x : { &L, &R })
            { pk = std::max (pk, std::abs ((*x)[i])); d2 = std::max (d2, std::abs ((*x)[i + 1] - 2 * (*x)[i] + (*x)[i - 1])); }
        const float rough = d2 / (pk * std::pow (2.0f * sd::kPi * 220.0f / (float) sr, 2.0f));
        std::printf ("stepped orbit on a sine: roughness %.1fx a clean sine\n", rough);
        if (rough > 4.0f) { std::puts ("FAIL: clicks on stepped orbit"); ++fails; }
    }

    // 2e) Live parameter changes (jump in time, dragging time, repeats, pattern) stay click-free.
    {
        sd::SpatialDelay d;
        sd::Params p; p.taps = 12; p.timeMs = 300;
        d.setParams (p); d.prepare (sr);
        const int n = sr * 6, blk = 128;
        std::vector<float> L (n), R (n);
        for (int i = 0; i < n; ++i) L[i] = R[i] = 0.3f * std::sin (2.0f * sd::kPi * 220.0f * (float) i / (float) sr)
                                             * std::min (1.0f, (float) i / (0.1f * (float) sr));   // soft start: its echoes are not clicks
        for (int s = 0; s < n; s += blk)
        {
            const float sec = (float) s / (float) sr;
            if (sec >= 1 && sec < 2) p.timeMs = 300 + 600 * (sec - 1);       // dragging the knob
            if (s == 3 * sr) p.timeMs = 1800;                                  // sudden jump
            if (s == 4 * sr) { p.taps = 24; p.pattern = sd::Random; p.glide = 0; }
            if (s == 5 * sr) { p.taps = 3; p.pattern = sd::Spiral; p.timeMs = 120; }
            d.setParams (p);
            d.process (L.data() + s, R.data() + s, std::min (blk, n - s));
        }
        float pk = 0, d2 = 0;
        for (int i = sr / 2; i < n - 1; ++i)
            for (auto* x : { &L, &R })
            { pk = std::max (pk, std::abs ((*x)[i])); d2 = std::max (d2, std::abs ((*x)[i + 1] - 2 * (*x)[i] + (*x)[i - 1])); }
        const float rough = d2 / (pk * std::pow (2.0f * sd::kPi * 220.0f / (float) sr, 2.0f));
        std::printf ("live changes (time drag/jump, repeats, pattern): roughness %.1fx a clean sine\n", rough);
        if (rough > 4.0f) { std::puts ("FAIL: clicks on parameter changes"); ++fails; }
    }

    // 2f) Dragging the delay time shorter or longer never makes the echoes drop out.
    for (auto [from, to] : { std::pair<float, float> { 300, 60 }, { 60, 300 }, { 400, 60 } })
    {
        sd::SpatialDelay d;
        sd::Params p; p.taps = 12; p.timeMs = from; p.mix = 1;
        d.setParams (p); d.prepare (sr);
        const int n = sr * 5, blk = 128;
        std::vector<float> in (n), L (n), R (n);
        for (int i = 0; i < n; ++i)
        {
            float v = 0;
            for (float f : { 220.0f, 277.0f, 330.0f }) v += std::fmod ((float) i * f / (float) sr, 1.0f) * 2 - 1;
            in[i] = L[i] = R[i] = 0.1f * v * std::min (1.0f, (float) i / 4800.0f);
        }
        for (int s = 0; s < n; s += blk)
        {
            const float sec = (float) s / (float) sr;
            if (sec >= 1.5f && sec < 3.5f) { p.timeMs = from + (to - from) * (sec - 1.5f) / 2.0f; d.setParams (p); }
            d.process (L.data() + s, R.data() + s, std::min (blk, n - s));
        }
        std::vector<float> rms;
        for (int s = (int) (1.5f * sr); s + 480 < n; s += 480)
        {
            double e = 0;
            for (int k = 0; k < 480; ++k) { const float wv = 0.5f * (L[s + k] + R[s + k]) - 0.0f * in[s + k]; e += wv * wv; }
            rms.push_back ((float) std::sqrt (e / 480));
        }
        auto sorted = rms; std::sort (sorted.begin(), sorted.end());
        const float med = sorted[sorted.size() / 2];
        const int dips = (int) std::count_if (rms.begin(), rms.end(), [&] (float v) { return v < med * 0.5f; });
        std::printf ("drag time %.0f -> %.0f ms: quietest 10 ms = %.0f%% of median, dropouts %d\n", from, to, sorted[0] / med * 100, dips);
        if (dips > 0) { std::puts ("FAIL: echoes drop out while changing time"); ++fails; }
    }

    // 2g) Glide below 100 %: the echoes vanish and reappear once per interval, without clicks.
    for (auto [pattern, glide] : { std::pair<int, float> { sd::Orbit, 0.0f }, { sd::Random, 0.0f }, { sd::Random, 0.3f }, { sd::Orbit, 1.0f } })
    {
        sd::SpatialDelay d;
        sd::Params p; p.pattern = pattern; p.glide = glide; p.timeMs = 250; p.taps = 6; p.mix = 1; p.speed = 0.4f;
        d.setParams (p); d.prepare (sr);
        const int n = sr * 4;
        std::vector<float> in (n), L (n), R (n);
        for (int i = 0; i < n; ++i)
            in[i] = L[i] = R[i] = 0.3f * std::sin (2.0f * sd::kPi * 220.0f * (float) i / (float) sr) * std::min (1.0f, (float) i / 4800.0f);
        d.process (L.data(), R.data(), n);
        std::vector<float> rms;
        for (int s = 2 * sr; s + 96 < n; s += 96)
        {
            double e = 0;
            for (int k = 0; k < 96; ++k) { const float wv = 0.5f * (L[s + k] + R[s + k]) - 0.0f * in[s + k]; e += wv * wv; }
            rms.push_back ((float) std::sqrt (e / 96));
        }
        const float mx = *std::max_element (rms.begin(), rms.end());
        int gaps = 0; bool inGap = false;
        for (float v : rms) { if (v < mx * 0.05f && ! inGap) { ++gaps; inGap = true; } else if (v >= mx * 0.05f) inGap = false; }
        float pk = 0, d2 = 0;
        for (int i = sr; i < n - 1; ++i) { pk = std::max (pk, std::abs (L[i])); d2 = std::max (d2, std::abs (L[i + 1] - 2 * L[i] + L[i - 1])); }
        const float rough = d2 / (pk * std::pow (2.0f * sd::kPi * 220.0f / (float) sr, 2.0f));
        const int expect = glide < 0.999f ? 8 : 0;
        std::printf ("%s glide %.0f%%: %d silent gaps in 2 s (expect %d), roughness %.1fx\n",
                     pattern == sd::Random ? "random" : "orbit", glide * 100, gaps, expect, rough);
        if (std::abs (gaps - expect) > 1 || rough > 4.0f) { std::puts ("FAIL: vanish/reappear"); ++fails; }
    }

    // 2h) Loop: replays the last 8 random hops in order; survives saving and loading.
    for (auto [glide, loopSteps] : { std::pair<float, int> { 0.0f, 8 }, { 1.0f, 8 }, { 0.0f, 32 } })
    {
        sd::SpatialDelay d;
        sd::Params p; p.pattern = sd::Random; p.glide = glide; p.timeMs = 250; p.taps = 6;
        d.setParams (p); d.prepare (sr);
        std::vector<float> L (128), R (128);
        const int hop = sr / 4;
        std::vector<std::array<float, 3>> seq;
        long t = 0, next = (long) (hop * 0.97);
        auto run = [&] (sd::SpatialDelay& dd, float secs, std::vector<std::array<float, 3>>& out)
        {
            for (int s = 0; s < (int) (secs * sr); s += 128)
            {
                std::fill (L.begin(), L.end(), 0.0f); std::fill (R.begin(), R.end(), 0.0f);
                dd.process (L.data(), R.data(), 128); t += 128;
                if (t >= next) { out.push_back ({ dd.view[0].x.load(), dd.view[0].y.load(), dd.view[0].z.load() }); next += hop; }
            }
        };
        run (d, loopSteps == 32 ? 12.0f : 5.0f, seq);
        const size_t before = seq.size();
        p.loop = true; p.loopLen = loopSteps; d.setParams (p);
        run (d, loopSteps * 0.25f * 2.6f, seq);
        auto close = [] (const std::array<float, 3>& u, const std::array<float, 3>& v)
        { return std::abs (u[0] - v[0]) + std::abs (u[1] - v[1]) + std::abs (u[2] - v[2]) < 0.06f; };
        // after the press the flight repeats every 8 hops, and is made of the hops seen just before
        // (the last 8, or 7 of them plus the hop already under way at the moment of the press)
        int match = 0, total = 0;
        for (size_t k = 0; before + k + (size_t) loopSteps < seq.size(); ++k, ++total)
            match += close (seq[before + k], seq[before + k + (size_t) loopSteps]);
        int seen = 0;
        for (int j = 0; j < loopSteps; ++j)
            for (int k = 1; k <= loopSteps; ++k) if (close (seq[before + (size_t) j], seq[before - (size_t) k])) { ++seen; break; }
        if (seen < loopSteps - 1) match = 0;

        // save, then load into a fresh instance: the same flight must come back
        const auto saved = d.exportLoop();
        sd::SpatialDelay d2;
        d2.importLoop (saved);
        d2.setParams (p); d2.prepare (sr);
        std::vector<std::array<float, 3>> seq2;
        t = 0; next = (long) (hop * 0.97);
        run (d2, 4.0f, seq2);
        int found = 0;                         // every restored position is one of the looped 8
        for (size_t k = 1; k < seq2.size(); ++k)
            for (int j = 0; j < loopSteps; ++j) if (close (seq2[k], seq[before + (size_t) j])) { ++found; break; }
        std::printf ("loop %d steps (glide %.0f%%): repeats every %d hops %d/%d, made of hops seen before the press %d/%d, saved %zu values, restored %d/%zu\n",
                     loopSteps, glide * 100, loopSteps, match, total, seen, loopSteps, saved.size(), found, seq2.size() - 1);
        if (match < total - 1 || saved.size() != (size_t) (1 + loopSteps * sd::kMaxTaps * 3) || found < (int) seq2.size() - 2)
        { std::puts ("FAIL: random loop"); ++fails; }
    }

    // 2j) Loop head: shift the looped part further back, and choose the first step.
    {
        sd::SpatialDelay d;
        sd::Params p; p.pattern = sd::Random; p.glide = 0; p.timeMs = 100; p.taps = 6;
        d.setParams (p); d.prepare (sr);
        std::vector<float> L (128), R (128);
        auto run = [&] (float secs) { for (int s = 0; s < (int) (secs * sr); s += 128) { std::fill (L.begin(), L.end(), 0.0f); std::fill (R.begin(), R.end(), 0.0f); d.process (L.data(), R.data(), 128); } };
        run (4);   // 40 hops: the history is full (32)
        p.loop = true; p.loopLen = 8; d.setParams (p); run (0.05f);
        const auto A = d.exportLoop();
        const int stride = sd::kMaxTaps * 3;
        auto step = [&] (const std::vector<float>& v, int k) { return std::vector<float> (v.begin() + 1 + k * stride, v.begin() + 1 + (k + 1) * stride); };
        d.loopStartReq.store (3); run (0.05f);
        const auto B = d.exportLoop();
        bool rot = B.size() == A.size();
        for (int k = 0; k < 8 && rot; ++k) rot = step (B, k) == step (A, (k + 3) % 8);
        d.loopShiftReq.store (2); run (0.05f);   // ends 2 hops earlier, still from step 3
        const auto C = d.exportLoop();
        bool shifted = true;   // unrotated: C0[k + 2] == A[k] for k < 6, i.e. C[(k + 2 - 3 + 8) % 8] == A[k]
        for (int k = 0; k < 6 && shifted; ++k) shifted = step (C, (k + 2 - 3 + 8) % 8) == step (A, k);
        d.loopShiftReq.store (100); run (0.05f);
        const int mx = d.loopShiftMax.load(), now = d.loopShiftNow.load();
        d.loopShiftReq.store (0); d.loopStartReq.store (0); run (0.05f);
        const bool back = d.exportLoop() == A;
        // a recalled loop: the first step can be chosen, the range can't move
        d.importLoop (B); run (0.1f);
        d.loopShiftReq.store (3); d.loopStartReq.store (5); run (0.05f);
        const auto D = d.exportLoop();
        bool rotImp = ! d.loopLive.load() && d.loopShiftNow.load() == 0;
        for (int k = 0; k < 8 && rotImp; ++k) rotImp = step (D, k) == step (B, (k + 5) % 8);
        std::printf ("loop head: first step rotates %s, range shifts back %s, max shift %d (now %d), back to start %s, recalled loop rotates only %s\n",
                     rot ? "yes" : "NO", shifted ? "yes" : "NO", mx, now, back ? "yes" : "NO", rotImp ? "yes" : "NO");
        if (! rot || ! shifted || mx != 24 || now != 24 || ! back || ! rotImp) { std::puts ("FAIL: loop head"); ++fails; }
    }

    // 2i) History support: fixes and length changes are counted, and a recalled loop is used
    //     as it is (never re-captured), even when Loop / Loop Steps arrive a little later.
    {
        sd::SpatialDelay d;
        sd::Params p; p.pattern = sd::Random; p.glide = 0; p.timeMs = 250; p.taps = 6;
        d.setParams (p); d.prepare (sr);
        std::vector<float> L (128), R (128);
        auto run = [&] (float secs) { for (int s = 0; s < (int) (secs * sr); s += 128) { std::fill (L.begin(), L.end(), 0.0f); std::fill (R.begin(), R.end(), 0.0f); d.process (L.data(), R.data(), 128); } };
        run (3);
        p.loop = true; p.loopLen = 8; d.setParams (p); run (0.1f);
        const auto A = d.exportLoop();
        p.loopLen = 16; d.setParams (p); run (0.1f);
        const int f1 = d.freshCaptures.load(), r1 = d.resizeCaptures.load();
        p.loop = false; d.setParams (p); run (2);
        p.loop = true; p.loopLen = 4; d.setParams (p); run (0.1f);
        const auto B = d.exportLoop();
        const int f2 = d.freshCaptures.load(), r2 = d.resizeCaptures.load();

        // recall A (8 steps) while B (4 steps) loops; the Loop Steps change arrives 3 updates later
        d.importLoop (A); run (0.002f);
        p.loopLen = 8; d.setParams (p); run (0.2f);
        const bool sameAsA = d.exportLoop() == A;
        const int f3 = d.freshCaptures.load(), r3 = d.resizeCaptures.load();

        // recall B with Loop off; Loop comes on 0.1 s later
        p.loop = false; d.setParams (p); run (0.5f);
        d.importLoop (B); run (0.1f);
        p.loop = true; p.loopLen = 4; d.setParams (p); run (0.2f);
        const bool sameAsB = d.exportLoop() == B;
        const int f4 = d.freshCaptures.load(), r4 = d.resizeCaptures.load();

        // the recalled loop really plays: positions come from B
        std::vector<std::array<float, 3>> pts;
        for (int k = 0; k < 12; ++k) { run (0.25f); pts.push_back ({ d.view[0].x.load(), d.view[0].y.load(), d.view[0].z.load() }); }
        int onB = 0;
        for (auto& q : pts)
            for (int st = 0; st < 4; ++st)
            {
                const float a = B[1 + (size_t) st * sd::kMaxTaps * 3], rf = B[2 + (size_t) st * sd::kMaxTaps * 3], hf = B[3 + (size_t) st * sd::kMaxTaps * 3];
                const float r = std::max (0.6f, p.radius * rf);
                if (std::abs (q[0] - r * std::sin (a)) + std::abs (q[1] - p.height * hf) + std::abs (q[2] + r * std::cos (a)) < 0.05f) { ++onB; break; }
            }
        std::printf ("history: fixes %d->%d, length changes %d, after recalls fixes %d/%d resizes %d/%d, kept A %s, kept B %s, positions from B %d/12\n",
                     f1, f2, r1, f3, f4, r3, r4, sameAsA ? "yes" : "no", sameAsB ? "yes" : "no", onB);
        if (f1 != 1 || r1 != 1 || f2 != 2 || r2 != 1 || f3 != 2 || r3 != 1 || f4 != 2 || r4 != 1 || ! sameAsA || ! sameAsB || onB < 11)
        { std::puts ("FAIL: loop history support"); ++fails; }
    }

    // 3) Demo render: plucked notes through the orbit preset.
    {
        sd::SpatialDelay d;
        sd::Params p; d.setParams (p); d.prepare (sr);
        const int n = sr * 8;
        std::vector<float> L (n, 0), R (n, 0);
        const float notes[][2] = { {0, 64}, {0.5f, 67}, {0.75f, 71}, {4, 62}, {4.5f, 66}, {4.75f, 69} };
        uint32_t seed = 7;
        for (auto& nt : notes)
        {
            int start = (int) (nt[0] * sr), N = (int) (sr / (440.0f * std::pow (2.0f, (nt[1] - 69) / 12.0f)));
            std::vector<float> ring (N);
            for (auto& r : ring) { seed = seed * 1664525u + 1013904223u; r = (seed >> 9) / 4194304.0f - 1.0f; }
            for (int i = 0; i < sr && start + i < n; ++i) { int k = i % N, m = (k + 1) % N; float v = ring[k]; ring[k] = 0.996f * 0.5f * (ring[k] + ring[m]); L[start + i] += v * 0.4f; }
        }
        R = L;
        d.process (L.data(), R.data(), n);
        writeWav ("demo_orbit.wav", L, R, sr);
        std::puts ("wrote demo_orbit.wav");
    }

    {
        sd::SpatialDelay d;
        sd::Params p; p.pattern = sd::Random; p.taps = 8; p.timeMs = 240; p.decay = 0.8f; p.glide = 0; p.radius = 2.8f; p.height = 1.8f; p.toneHz = 9000;
        d.setParams (p); d.prepare (sr);
        const int n = sr * 8;
        std::vector<float> L (n, 0), R (n, 0);
        for (int t = 0; t < 4; ++t)          // short clicks of filtered noise, one every 2 s
        {
            uint32_t seed = 11 + t; float z = 0;
            for (int i = 0; i < 1500; ++i) { seed = seed * 1664525u + 1013904223u; float v = (seed >> 9) / 4194304.0f - 1.0f; z = z * 0.6f + v * 0.4f; L[t * 2 * sr + i] = z * 0.8f * std::exp (-i / 300.0f); }
        }
        R = L;
        d.process (L.data(), R.data(), n);
        writeWav ("demo_random.wav", L, R, sr);
        std::puts ("wrote demo_random.wav");
    }

    std::printf (fails ? "%d test(s) failed\n" : "all tests passed\n", fails);
    return fails;
}
