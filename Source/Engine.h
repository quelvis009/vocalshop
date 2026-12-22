#pragma once
#include <JuceHeader.h>

struct Slice { int start = 0, end = 0; float midi = 60.0f; };
struct Sample { juce::AudioBuffer<float> audio; std::vector<Slice> slices; double sr = 44100.0; };
struct Step { int slice = -1, degree = 0, length = 1; bool reverse = false; };
using Pattern = std::array<Step, 32>;   // 2 compases en semicorcheas

struct Settings {
    float pitch = 0, tune = 1, stutter = 0, reverse = 0, lowCut = 0, air = 0, cutoff = 1,
          revMix = .2f, revSize = .5f, dlyMix = .2f, dlyFb = .35f, width = .5f, gain = .8f, swing = 0;
    int key = 0, scale = 1, dlyTime = 2;
    bool tape = false;
};

namespace music {
inline const std::vector<int>& scaleNotes (int s)
{
    static const std::vector<int> t[] = { {0,2,4,5,7,9,11}, {0,2,3,5,7,8,10}, {0,2,3,5,7,8,11},
        {0,2,4,7,9}, {0,3,5,7,10}, {0,2,3,5,7,9,10}, {0,1,3,5,7,8,10} };
    return t[juce::jlimit (0, 6, s)];
}
inline int snap (float midi, int key, int scale)
{
    int best = juce::roundToInt (midi); float dist = 99.0f;
    for (int n = (int) midi - 7; n <= (int) midi + 7; ++n)
        for (int s : scaleNotes (scale))
            if (((n - key) % 12 + 12) % 12 == s && std::abs ((float) n - midi) < dist) { dist = std::abs ((float) n - midi); best = n; }
    return best;
}
inline int moveDegrees (int note, int steps, int key, int scale)
{
    for (int i = 0; i < std::abs (steps); ++i)
        do { note += steps > 0 ? 1 : -1; } while (snap ((float) note, key, scale) != note);
    return note;
}
}

namespace analysis {
// Nota aproximada de un fragmento (autocorrelación normalizada, voz o instrumento solo)
inline float detectMidi (const juce::AudioBuffer<float>& b, int start, int end, double sr)
{
    const int minLag = (int) (sr / 900.0), maxLag = (int) (sr / 70.0);
    const int win = juce::jmin (2048, end - start - maxLag);
    if (win < 512) return 60.0f;
    const float* x = b.getReadPointer (0) + start + juce::jmax (0, (end - start - win - maxLag) / 3);
    std::vector<float> d ((size_t) maxLag + 1, 1.0f);
    float running = 0;
    for (int lag = 1; lag <= maxLag; ++lag)
    {
        float sum = 0;
        for (int i = 0; i < win; ++i) { const float v = x[i] - x[i + lag]; sum += v * v; }
        running += sum;
        d[(size_t) lag] = running > 0 ? sum * (float) lag / running : 1.0f;
    }
    for (int lag = minLag; lag < maxLag; ++lag)
        if (d[(size_t) lag] < 0.2f)
        {
            while (lag + 1 < maxLag && d[(size_t) lag + 1] < d[(size_t) lag]) ++lag;
            return 69.0f + 12.0f * std::log2 ((float) (sr / lag) / 440.0f);
        }
    return 60.0f;
}

// Cortes automáticos: busca subidas bruscas de energía (sílabas y golpes)
inline void slice (Sample& s)
{
    s.slices.clear();
    const int n = s.audio.getNumSamples(), hop = 512;
    std::vector<std::pair<float, int>> onsets;
    float previous = 0;
    const float peak = s.audio.getMagnitude (0, n);
    for (int p = 0; p + hop <= n; p += hop)
    {
        const float e = s.audio.getRMSLevel (0, p, hop);
        const float rise = e - previous;
        if (rise > peak * 0.04f && e > peak * 0.05f) onsets.push_back ({ rise, p });
        previous = e;
    }
    std::sort (onsets.rbegin(), onsets.rend());
    std::vector<int> points;
    const int minGap = (int) (s.sr * 0.15);
    for (auto& o : onsets)
    {
        if ((int) points.size() >= 16) break;
        if (std::all_of (points.begin(), points.end(), [&] (int q) { return std::abs (q - o.second) >= minGap; }))
            points.push_back (o.second);
    }
    if (points.size() < 4)   // sonido continuo: partes iguales
    {
        points.clear();
        const int parts = juce::jlimit (1, 8, n / juce::jmax (1, minGap));
        for (int i = 0; i < parts; ++i) points.push_back (i * (n / parts));
    }
    std::sort (points.begin(), points.end());
    for (size_t i = 0; i < points.size(); ++i)
    {
        Slice sl; sl.start = points[i]; sl.end = i + 1 < points.size() ? points[i + 1] : n;
        sl.midi = detectMidi (s.audio, sl.start, sl.end, s.sr);
        s.slices.push_back (sl);
    }
}
}

inline Pattern makePattern (juce::int64 seed, int style, int numSlices)
{
    // Pasos característicos de cada estilo (bit = semicorchea dentro de un compás)
    static const int accents[] = { 0x9249, 0x4489, 0x2529, 0x5555, 0x0949, 0x1111, 0x1155 };
    static const float fill[]  = { .15f, .30f, .20f, .10f, .25f, .05f, .15f };
    Pattern p;
    if (numSlices < 1) return p;
    juce::Random r (seed);
    const int a = r.nextInt (numSlices), b = r.nextInt (numSlices), c = r.nextInt (numSlices);
    for (int i = 0; i < 32; ++i)
    {
        const bool accent = (accents[juce::jlimit (0, 6, style)] >> (i % 16)) & 1;
        if (r.nextFloat() > (accent ? .85f : fill[juce::jlimit (0, 6, style)])) continue;
        const int picks[] = { a, a, b, c };
        const int degrees[] = { 0, 0, 0, 2, 4, -1, 1, 7 };
        p[(size_t) i] = { picks[r.nextInt (4)], degrees[r.nextInt (8)], style >= 5 ? 4 : 1 + r.nextInt (3), r.nextFloat() < .08f };
    }
    if (p[0].slice < 0) p[0] = { a, 0, 2, false };
    return p;
}

// Toca los cortes y aplica los efectos. Se usa en vivo y al exportar.
class Engine
{
public:
    void prepare (double rate, int maxBlock)
    {
        sr = rate;
        reverb.setSampleRate (rate);
        delay.setSize (2, (int) (rate * 4.0));
        wet.setSize (2, maxBlock);
        reset();
    }
    void stopVoices() { for (auto& v : voices) v.active = false; }
    void reset()
    {
        for (auto& v : voices) v.active = false;
        delay.clear(); reverb.reset(); write = 0;
        for (int c = 0; c < 2; ++c) { hp[c] = 0; low[c] = 0; lp1[c] = 0; lp2[c] = 0; }
    }
    void trigger (const Sample& s, const Settings& set, int index, int degree, int length, bool reverse)
    {
        if (index < 0 || index >= (int) s.slices.size()) return;
        const auto& sl = s.slices[(size_t) index];
        if (sl.end - sl.start < 64 || sl.end > s.audio.getNumSamples()) return;
        for (auto& v : voices) v.release = true;   // monofónico, como un chop clásico
        auto* v = &voices[(size_t) (next = (next + 1) % (int) voices.size())];
        const int target = music::moveDegrees (music::snap (sl.midi, set.key, set.scale), degree, set.key, set.scale);
        const float semis = set.pitch + set.tune * ((float) target - sl.midi);
        *v = Voice();
        v->active = true; v->start = sl.start; v->end = sl.end;
        v->ratio = std::pow (2.0, semis / 12.0);
        v->speed = s.sr / sr;
        v->tape = set.tape; v->reverse = reverse; v->remaining = length;
    }
    void render (const Sample& s, const Settings& set, juce::AudioBuffer<float>& out, int from, int num, double bpm)
    {
        wet.clear();
        const int grain = 2048;
        for (auto& v : voices)
        {
            if (! v.active) continue;
            const int len = v.end - v.start;
            for (int i = 0; i < num && v.active; ++i)
            {
                const double travelled = v.time * v.speed * (v.tape ? v.ratio : 1.0);
                if (travelled >= len - 1 || v.env <= 0.0f && v.release) { v.active = false; break; }
                if (--v.remaining <= 0) v.release = true;
                v.env = v.release ? juce::jmax (0.0f, v.env - 0.004f) : juce::jmin (1.0f, v.env + 0.01f);
                const float edge = juce::jmin (1.0f, (float) (len - travelled) / 128.0f);
                for (int c = 0; c < 2; ++c)
                {
                    const int ch = juce::jmin (c, s.audio.getNumChannels() - 1);
                    float value = 0;
                    if (v.tape) value = read (s, ch, v, travelled);
                    else for (int g = 0; g < 2; ++g)   // cambia el tono sin cambiar la duración
                    {
                        const int phase = ((int) v.time + g * grain / 2) % grain;
                        const double origin = travelled - phase * v.speed;
                        const float window = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * phase / grain);
                        value += window * read (s, ch, v, origin + phase * v.speed * v.ratio);
                    }
                    wet.addSample (c, i, value * v.env * edge);
                }
                v.time += 1;
            }
        }

        const double beats[] = { 0.25, 0.5, 0.75, 1.0 };
        const int dly = juce::jlimit (1, delay.getNumSamples() - 1, (int) (beats[juce::jlimit (0, 3, set.dlyTime)] * 60.0 / bpm * sr));
        const float hpCoef = coef (20.0f * std::pow (40.0f, set.lowCut));
        const float airCoef = coef (6000.0f);
        const float lpCoef = coef (200.0f * std::pow (100.0f, set.cutoff));
        float* l = wet.getWritePointer (0); float* r = wet.getWritePointer (1);
        for (int i = 0; i < num; ++i)
        {
            float in[2] = { l[i], r[i] };
            for (int c = 0; c < 2; ++c)
            {
                hp[c] += hpCoef * (in[c] - hp[c]); in[c] -= hp[c];
                low[c] += airCoef * (in[c] - low[c]); in[c] += (in[c] - low[c]) * set.air * 2.0f;
                lp1[c] += lpCoef * (in[c] - lp1[c]); lp2[c] += lpCoef * (lp1[c] - lp2[c]); in[c] = lp2[c];
            }
            const int rp = (write - dly + delay.getNumSamples()) % delay.getNumSamples();
            const float dl = delay.getSample (0, rp), dr = delay.getSample (1, rp);
            delay.setSample (0, write, (in[0] + in[1]) * 0.5f + dr * set.dlyFb);   // ping-pong
            delay.setSample (1, write, dl * set.dlyFb);
            write = (write + 1) % delay.getNumSamples();
            l[i] = in[0] + dl * set.dlyMix; r[i] = in[1] + dr * set.dlyMix;
        }
        juce::Reverb::Parameters rv;
        rv.roomSize = set.revSize; rv.wetLevel = set.revMix * 0.5f; rv.dryLevel = 0.6f * (1.0f - set.revMix * 0.4f);
        rv.width = set.width; rv.damping = 0.4f;
        reverb.setParameters (rv);
        reverb.processStereo (l, r, num);
        for (int i = 0; i < num; ++i)
        {
            const float mid = (l[i] + r[i]) * 0.5f, side = (l[i] - r[i]) * set.width;
            l[i] = std::tanh ((mid + side) * set.gain * 1.4f);
            r[i] = std::tanh ((mid - side) * set.gain * 1.4f);
        }
        for (int c = 0; c < out.getNumChannels(); ++c) out.addFrom (c, from, wet, juce::jmin (c, 1), 0, num);
    }
    double sr = 44100.0;
private:
    struct Voice { bool active = false, release = false, tape = false, reverse = false; int start = 0, end = 0, remaining = 0;
                   double time = 0, ratio = 1, speed = 1; float env = 0; };
    static float read (const Sample& s, int ch, const Voice& v, double pos)
    {
        const int len = v.end - v.start;
        pos = juce::jlimit (0.0, (double) len - 2, pos);
        if (v.reverse) pos = len - 2 - pos;
        const int i = (int) pos; const float f = (float) (pos - i);
        const float* d = s.audio.getReadPointer (ch) + v.start;
        return d[i] + f * (d[i + 1] - d[i]);
    }
    float coef (float hz) const { return 1.0f - std::exp (-juce::MathConstants<float>::twoPi * juce::jmin (hz, (float) sr * 0.45f) / (float) sr); }
    std::array<Voice, 6> voices; int next = 0, write = 0;
    juce::AudioBuffer<float> delay, wet; juce::Reverb reverb;
    float hp[2] {}, low[2] {}, lp1[2] {}, lp2[2] {};
};

// Secuenciador: dispara los pasos del patrón dentro de un bloque de audio
inline void renderPattern (Engine& e, const Sample& s, const Settings& set, const Pattern& p,
                           juce::AudioBuffer<float>& out, double& beat, double bpm, int from, int num)
{
    const double perSample = bpm / 60.0 / e.sr;
    const double stepLen = 0.25;
    int done = 0;
    while (done < num)
    {
        const auto n = (juce::int64) std::floor (beat / stepLen);
        auto onset = [&] (juce::int64 k) { return k * stepLen + ((k & 1) ? set.swing * 0.12 : 0.0); };
        auto next = n; while (onset (next) <= beat - perSample) ++next;
        const int until = (int) std::ceil ((onset (next) - beat) / perSample);
        if (until <= 0)
        {
            const Step& st = p[(size_t) (next % 32)];
            if (st.slice >= 0)
            {
                juce::Random r (next % 32 + 7);
                const bool rev = st.reverse || r.nextFloat() < set.reverse;
                const bool stut = r.nextFloat() < set.stutter;
                const int length = stut ? (int) (e.sr * 60.0 / bpm / 8.0) : (int) (st.length * stepLen * 60.0 / bpm * e.sr);
                e.trigger (s, set, st.slice, st.degree, length, rev);
            }
        }
        // repetición rápida (stutter) a mitad del paso
        const Step& cur = p[(size_t) (n % 32)];
        const int half = (int) std::ceil (((n + 0.5) * stepLen - beat) / perSample);
        if (half == 0 && cur.slice >= 0)
        {
            juce::Random r (n % 32 + 7); r.nextFloat();
            if (r.nextFloat() < set.stutter) e.trigger (s, set, cur.slice, cur.degree, (int) (e.sr * 60.0 / bpm / 8.0), cur.reverse);
        }
        int chunk = num - done;
        const int toNext = (int) std::ceil ((onset (until <= 0 ? next + 1 : next) - beat) / perSample);
        if (toNext > 0) chunk = juce::jmin (chunk, toNext);
        if (half > 0) chunk = juce::jmin (chunk, half);
        e.render (s, set, out, from + done, chunk, bpm);
        done += chunk;
        beat += chunk * perSample;
    }
}
