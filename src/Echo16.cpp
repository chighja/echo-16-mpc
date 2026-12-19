// Echo16.cpp - ECHO-16: a 15-model delay for the MPC, by BIG1990 (original design).
//
// SPDX-License-Identifier: MIT
//
// Controls: Model, Time (or tempo Division), Repeats, Tweak, Tweez, Mix. What Tweak and Tweez do depends on the model.
// Everything on the audio thread is allocation free; all memory is created in prepare().

#include <cmath>
#include <vector>
#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/delay_line.h"
#include "dsp/onepole.h"
#include "dsp/smoother.h"
#include "dsp/tempo.h"

using namespace mpc::dsp;

namespace {
enum Model { kTube, kTape, kMulti, kSweep, kAnalog, kAnalogMod, kLoRes, kDigital, kDigitalMod,
             kDual, kPingPong, kPitch, kReverse, kDucked, kAutoVol, kNumModels };

const char* kModelNames[kNumModels] = { "Tube Echo", "Tape Echo", "Multi-Head", "Sweep Echo", "Analog", "Analog Mod",
    "Lo-Res", "Digital", "Digital Mod", "Dual Delay", "Ping Pong", "Pitch Echo", "Reverse", "Ducked", "Auto-Vol" };

constexpr int kHeadMasks[12] = { 1, 2, 4, 8, 3, 6, 12, 5, 10, 9, 7, 14 };

struct Chan
{
    DelayLine dl, ps;          // main delay, pitch-shifter buffer
    OnePoleLP lp1, lp2, tone;  // loop filters
    OnePoleHP hp;
    std::vector<float> rv[2];                       // reverse model: two chunk buffers (record one, play the other backwards)
    int rvSel = 0, rvP = 0, rvT = 0, rvPrevT = 0;
    float psPh = 0.0f, shHold = 0.0f, shCnt = 0.0f, rvPh = 0.0f, noise = 0.0f;
    unsigned rng = 12345u;
    void reset() { dl.reset(); ps.reset(); lp1.reset(); lp2.reset(); tone.reset(); hp.reset(); rvSel = rvP = rvT = rvPrevT = 0; for (auto& b : rv) std::fill(b.begin(), b.end(), 0.0f); psPh = shHold = shCnt = rvPh = noise = 0.0f; }
    float rnd() { rng = rng * 1664525u + 1013904223u; return (float)(int)(rng >> 8) * (1.0f / 8388608.0f) - 1.0f; }
};
}

class Echo16 : public mpc::Plugin
{
public:
    enum Params { kModel, kSync, kDivision, kTime, kRepeats, kTweak, kTweez, kMix, kOutput, kNumParams };

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "ECHO-16";
        i.vendor = "BIG1990";
        i.uniqueId = MPC_FOURCC('B', 'E', 'c', '6');
        i.version = 1000;
        i.isInstrument = false;
        i.numInputs = 2;
        i.numOutputs = 2;
        i.tailSamples = 0;
        return i;
    }

    Echo16() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        addParam(choiceParam("model", "Model", std::vector<std::string>(kModelNames, kModelNames + kNumModels), kTape));
        addParam(choiceParam("sync", "Sync", {"Off", "On"}, 1));
        addParam(choiceParam("div", "Division", divisionNames(), kDivisionEighth));
        addParam(logParam("time", "Time", 20.0f, 2500.0f, 380.0f, "ms", 0));
        addParam(floatParam("repeats", "Repeats", 0.0f, 100.0f, 35.0f, "%", 0));
        addParam(floatParam("tweak", "Tweak", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("tweez", "Tweez", 0.0f, 100.0f, 50.0f, "%", 0));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 35.0f, "%", 0));
        addParam(floatParam("output", "Output", -12.0f, 6.0f, 0.0f, "dB", 1));
        if (numParams() != kNumParams) mpc::log("ECHO-16: parameter count mismatch");

        auto prog = [this](const char* name, std::initializer_list<std::pair<int, float>> o)
        {
            std::vector<float> v((size_t)numParams());
            for (int i = 0; i < numParams(); ++i) v[(size_t)i] = param(i).def;
            for (const auto& e : o) v[(size_t)e.first] = e.second;
            addProgram(name, std::move(v));
        };
        prog("Tape Echo", {{kSync, 1}, {kDivision, 9}});
        prog("Tube Slap", {{kSync, 1}, {kDivision, 4}, {kModel, kTube}, {kTime, 120}, {kRepeats, 18}, {kTweak, 45}, {kTweez, 60}, {kMix, 30}});
        prog("Space Heads", {{kSync, 1}, {kDivision, 10}, {kModel, kMulti}, {kTime, 520}, {kRepeats, 55}, {kTweak, 75}, {kTweez, 40}, {kMix, 40}});
        prog("Sweep Dream", {{kSync, 1}, {kDivision, 10}, {kModel, kSweep}, {kTime, 450}, {kRepeats, 50}, {kTweak, 25}, {kTweez, 45}, {kMix, 35}});
        prog("Warm Analog", {{kSync, 1}, {kDivision, 5}, {kModel, kAnalog}, {kTime, 330}, {kRepeats, 40}, {kTweak, 30}, {kTweez, 35}, {kMix, 32}});
        prog("Chorus Echo", {{kSync, 1}, {kDivision, 9}, {kModel, kAnalogMod}, {kTime, 400}, {kRepeats, 42}, {kTweak, 30}, {kTweez, 40}, {kMix, 35}});
        prog("Crunch Echo", {{kSync, 1}, {kDivision, 8}, {kModel, kLoRes}, {kTime, 300}, {kRepeats, 45}, {kTweak, 70}, {kTweez, 30}, {kMix, 30}});
        prog("Clean Digital", {{kSync, 1}, {kDivision, 9}, {kModel, kDigital}, {kTime, 360}, {kRepeats, 30}, {kTweak, 20}, {kTweez, 85}, {kMix, 30}});
        prog("Dotted Eighth", {{kModel, kDigital}, {kSync, 1}, {kDivision, 9}, {kRepeats, 38}, {kTweak, 25}, {kTweez, 80}, {kMix, 30}});
        prog("Clean Chorus Echo", {{kSync, 1}, {kDivision, 9}, {kModel, kDigitalMod}, {kTime, 380}, {kRepeats, 40}, {kTweak, 28}, {kTweez, 38}, {kMix, 32}});
        prog("Dual Taps", {{kSync, 1}, {kDivision, 10}, {kModel, kDual}, {kTime, 420}, {kRepeats, 40}, {kTweak, 45}, {kTweez, 90}, {kMix, 35}});
        prog("Ping Pong", {{kModel, kPingPong}, {kSync, 1}, {kDivision, kDivisionQuarter}, {kRepeats, 45}, {kTweak, 100}, {kTweez, 60}, {kMix, 32}});
        prog("Octave Up Echoes", {{kSync, 1}, {kDivision, 10}, {kModel, kPitch}, {kTime, 500}, {kRepeats, 45}, {kTweak, 100}, {kTweez, 55}, {kMix, 35}});
        prog("Reverse Wash", {{kSync, 1}, {kDivision, 12}, {kModel, kReverse}, {kTime, 700}, {kRepeats, 35}, {kTweak, 60}, {kTweez, 15}, {kMix, 45}});
        prog("Ducked Echo", {{kSync, 1}, {kDivision, 9}, {kModel, kDucked}, {kTime, 400}, {kRepeats, 45}, {kTweak, 75}, {kTweez, 50}, {kMix, 40}});
        prog("Swell Echo", {{kSync, 1}, {kDivision, 10}, {kModel, kAutoVol}, {kTime, 480}, {kRepeats, 50}, {kTweak, 50}, {kTweez, 40}, {kMix, 45}});
    }

    void prepare(double sr, int) override
    {
        const int maxS = (int)(sr * 2.7);
        for (auto& c : ch_) { c.dl.prepare(maxS); c.ps.prepare((int)(sr * 0.15)); c.rv[0].assign((size_t)maxS + 8, 0.0f); c.rv[1].assign((size_t)maxS + 8, 0.0f); }
        time_.setTime(110.0f, sr);
        fb_.setTime(25.0f, sr); mix_.setTime(25.0f, sr); tk_.setTime(30.0f, sr); tz_.setTime(30.0f, sr);
        sr_ = (float)sr;
    }

    void reset() override
    {
        for (auto& c : ch_) c.reset();
        snapNext_ = true;
        mix_.snap(get(kMix) * 0.01f); tk_.snap(get(kTweak) * 0.01f); tz_.snap(get(kTweez) * 0.01f);
        p35_ = p55_ = p63_ = 0.0f; env_ = 0.0f; duck_ = 0.0f; swell_ = 0.0f;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const float sr = (float)ctx.sampleRate;
        sr_ = sr;
        const int model = getInt(kModel);
        float ms = getInt(kSync) == 1 ? beatsToSeconds(divisionBeats(getInt(kDivision)), ctx.transport.bpm) * 1000.0f : get(kTime);
        ms = clamp(ms, 5.0f, 2500.0f);
        time_.setTarget(msToSamples(ms, sr));
        if (snapNext_) { time_.snap(msToSamples(ms, sr)); fb_.snap(get(kRepeats) * 0.01f * 1.05f); snapNext_ = false; }
        fb_.setTarget(get(kRepeats) * 0.01f * 1.05f);
        mix_.setTarget(get(kMix) * 0.01f);
        tk_.setTarget(get(kTweak) * 0.01f);
        tz_.setTarget(get(kTweez) * 0.01f);
        const float outGain = dbToGain(get(kOutput));
        const float tkb = get(kTweak) * 0.01f, tzb = get(kTweez) * 0.01f;

        // per-block filter settings (cutoffs follow Tweak / Tweez)
        float hpHz = 30.0f, lpHz = 12000.0f, lp2Hz = 18000.0f, toneHz = 18000.0f;
        switch (model)
        {
            case kTube:      lpHz = 1800.0f + 7000.0f * tzb; hpHz = 60.0f; break;
            case kTape:      lpHz = 9000.0f - 6500.0f * tzb; hpHz = 40.0f + 200.0f * tzb; break;
            case kMulti:     lpHz = 9000.0f - 5500.0f * tzb; hpHz = 60.0f; break;
            case kSweep:     lpHz = 3500.0f; hpHz = 80.0f; break;
            case kAnalog:    hpHz = 30.0f * std::pow(16.0f, tkb); lpHz = 1500.0f + 6500.0f * tzb; break;
            case kAnalogMod: lpHz = 4200.0f; hpHz = 70.0f; break;
            case kLoRes:     lpHz = 9000.0f; hpHz = 40.0f; break;
            case kDigital:   hpHz = 20.0f * std::pow(40.0f, tkb); lpHz = 20000.0f * std::pow(0.1f, tzb > 0.0f ? 1.0f - tzb : 1.0f) ; break;
            case kDigitalMod:lpHz = 12000.0f; hpHz = 40.0f; break;
            case kPingPong:  lpHz = 1500.0f + 10500.0f * tzb; hpHz = 60.0f; break;
            case kPitch:     lpHz = 1800.0f + 9000.0f * tzb; hpHz = 60.0f; break;
            case kReverse:   lpHz = 1500.0f + 10500.0f * tkb; hpHz = 60.0f; break;
            case kDucked:    lpHz = 10000.0f; hpHz = 50.0f; break;
            case kAutoVol:   lpHz = 8000.0f; hpHz = 50.0f; break;
            case kDual:      lpHz = 9000.0f; hpHz = 50.0f; break;
            default: break;
        }
        lpHz = clamp(lpHz, 200.0f, sr * 0.45f); hpHz = clamp(hpHz, 10.0f, 2000.0f);
        for (auto& c : ch_) { c.lp1.setCutoff(lpHz, sr); c.lp2.setCutoff(clamp(lp2Hz, 200.0f, sr * 0.45f), sr); c.hp.setCutoff(hpHz, sr); c.tone.setCutoff(clamp(toneHz, 200.0f, sr * 0.45f), sr); }

        const float* inL = ctx.inputs[0];
        const float* inR = ctx.numInputs > 1 ? ctx.inputs[1] : ctx.inputs[0];
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];

        for (int i = 0; i < ctx.numFrames; ++i)
        {
            const float d = clamp(time_.process(), 8.0f, (float)ch_[0].dl.maxDelay() - 64.0f);
            const float fb = fb_.process(), mix = mix_.process(), tk = tk_.process(), tz = tz_.process();
            const float dry[2] = { inL[i], inR[i] };
            float wet[2] = { 0.0f, 0.0f };

            // envelope follower on the input (used by Ducked and Auto-Vol)
            const float a = std::max(std::fabs(dry[0]), std::fabs(dry[1]));
            env_ += (a > env_ ? 0.02f : 0.0008f) * (a - env_);

            p35_ += 0.35f / sr; p35_ -= std::floor(p35_); p55_ += 0.55f / sr; p55_ -= std::floor(p55_); p63_ += 6.3f / sr; p63_ -= std::floor(p63_);
            switch (model)
            {
            case kDual:
            {
                static const float ratios[7] = { 0.25f, 0.3333f, 0.5f, 0.6667f, 0.75f, 0.875f, 1.0f };
                const float r = ratios[std::min(6, (int)(tk * 7.0f))];
                const float mono = 0.5f * (dry[0] + dry[1]);
                const float A = ch_[0].dl.readLinear(d), B = ch_[0].dl.readLinear(std::max(8.0f, d * r));
                float fbs = ch_[0].lp1.process(ch_[0].hp.process(0.5f * (A + B)));
                ch_[0].dl.write(mono + softClip(fbs * fb));
                const float sp = tz;                       // 0 = both centred, 1 = hard left / right
                wet[0] = A * (1.0f - 0.5f * sp) + B * (0.5f * sp) ;
                wet[1] = B * (1.0f - 0.5f * sp) + A * (0.5f * sp);
                break;
            }
            case kPingPong:
            {
                const float mono = 0.5f * (dry[0] + dry[1]);
                const float wL = ch_[0].dl.readLinear(d), wR = ch_[1].dl.readLinear(d);
                const float fL = softClip(ch_[0].lp1.process(ch_[0].hp.process(wL)));
                const float fR = softClip(ch_[1].lp1.process(ch_[1].hp.process(wR)));
                ch_[0].dl.write(mono + fR * fb);
                ch_[1].dl.write(fL * fb);
                const float w = tk;                         // width: 0 mono, 1 full ping-pong
                const float m = 0.5f * (wL + wR);
                wet[0] = m + (wL - m) * w; wet[1] = m + (wR - m) * w;
                break;
            }
            default:
                for (int c = 0; c < 2; ++c) wet[c] = monoModel(model, c, dry[c], d, fb, tk, tz, sr);
                break;
            }

            // output-stage models that shape the wet signal
            if (model == kDucked)
            {
                const float rel = 0.0004f + 0.004f * (1.0f - tz);
                duck_ += (env_ > duck_ ? 0.05f : rel * 0.05f) * (env_ - duck_);
                const float g = 1.0f / (1.0f + tk * 14.0f * duck_);
                wet[0] *= g; wet[1] *= g;
            }
            else if (model == kAutoVol)
            {
                const float thr = 0.003f + 0.05f * (1.0f - tz);
                const float swellMs = 50.0f + 1500.0f * tk;
                if (env_ > thr) swell_ -= 0.01f * (1.0f + swell_ * 4.0f);   // fast duck while you play
                else swell_ += 1.0f / (swellMs * 0.001f * sr);
                swell_ = clamp(swell_, 0.0f, 1.0f);
                wet[0] *= swell_; wet[1] *= swell_;
            }

            // Reverse is a true crossfade: Mix at 100% removes the dry signal. Other models keep the dry signal at full level.
            const float dg = (model == kReverse) ? std::cos(mix * 1.5707963f) : 1.0f;
            const float wg = (model == kReverse) ? std::sin(mix * 1.5707963f) * 1.2f : mix * 1.2f;
            outL[i] = sanitize(dry[0] * dg + wet[0] * wg) * outGain;
            outR[i] = sanitize(dry[1] * dg + wet[1] * wg) * outGain;
        }
    }

private:
    // One channel of the single-line models. Reads the tap, shapes the loop, writes the line, returns the wet signal.
    float monoModel(int model, int c, float x, float d, float fb, float tk, float tz, float sr)
    {
        Chan& ch = ch_[c];
        const float off = c ? 0.25f : 0.0f;
        float tap = 0.0f, fbs = 0.0f, wet = 0.0f, dd = d;
        auto sine = [](float p) { return std::sin(kTwoPi * (p - std::floor(p))); };
        switch (model)
        {
        case kTube:
        {
            dd = d * (1.0f + 0.0006f * sine(p35_ + off));
            tap = ch.dl.readLinear(dd);
            const float dr = 1.0f + tk * 7.0f, bias = 0.18f * tk;
            fbs = fastTanh(dr * tap + bias) - fastTanh(bias);
            fbs = ch.lp1.process(ch.hp.process(fbs / (0.7f + 0.3f * dr)));
            wet = tap;
            break;
        }
        case kTape:
        {
            const float wow = sine(p55_ + off) * 3.0f + sine(p63_ + off) * 0.35f + ch.noise * 0.4f;
            ch.noise += 0.0008f * (ch.rnd() - ch.noise);
            dd = d + tk * tk * wow * sr * 0.001f * 2.0f;
            tap = ch.dl.readLinear(dd);
            fbs = softClip(tap * (1.1f + tz * 0.8f));
            fbs = ch.lp1.process(ch.hp.process(fbs));
            wet = tap;
            break;
        }
        case kMulti:
        {
            const int mask = kHeadMasks[std::min(11, (int)(tk * 12.0f))];
            float sum = 0.0f; int n = 0;
            for (int h = 0; h < 4; ++h)
                if (mask & (1 << h)) { sum += ch.dl.readLinear(std::max(8.0f, d * 0.25f * (float)(h + 1))); ++n; }
            tap = n ? sum / std::sqrt((float)n) : 0.0f;
            fbs = softClip(ch.lp1.process(ch.hp.process(tap * 1.05f)));
            wet = tap;
            break;
        }
        case kSweep:
        {
            const float rate = 0.1f * std::pow(40.0f, tk);                      // 0.1 .. 4 Hz
            ch.rvPh += rate / sr; ch.rvPh -= std::floor(ch.rvPh);
            dd = d + tz * 10.0f * sr * 0.001f * sine(ch.rvPh + (c ? 0.25f : 0.0f));
            tap = ch.dl.readLinear(dd);
            fbs = softClip(ch.lp1.process(ch.hp.process(tap)));
            wet = tap;
            break;
        }
        case kAnalog:
        case kAnalogMod:
        case kDigitalMod:
        {
            float md = 0.0f;
            if (model != kAnalog)
            {
                const float rate = 0.1f * std::pow(50.0f, tk);                  // 0.1 .. 5 Hz
                ch.rvPh += rate / sr; ch.rvPh -= std::floor(ch.rvPh);
                md = tz * 4.5f * sr * 0.001f * sine(ch.rvPh + (c ? 0.25f : 0.0f));
            }
            tap = ch.dl.readLinear(d + md);
            fbs = ch.lp1.process(ch.hp.process(tap));
            if (model != kDigitalMod) fbs = softClip(fbs * 1.25f) * 0.9f;
            wet = tap;
            break;
        }
        case kLoRes:
        {
            tap = ch.dl.readLinear(d);
            const float bits = 16.0f - tk * 12.0f;
            const float q = std::pow(2.0f, bits - 1.0f);
            const int hold = 1 + (int)(tz * 15.0f);
            float s = ch.lp1.process(ch.hp.process(tap));
            if (++ch.shCnt >= (float)hold) { ch.shCnt = 0.0f; ch.shHold = std::floor(s * q + 0.5f) / q; }
            fbs = softClip(ch.shHold);
            wet = tap;
            break;
        }
        case kDigital:
        {
            tap = ch.dl.readLinear(d);
            fbs = ch.lp1.process(ch.hp.process(tap));
            wet = tap;
            break;
        }
        case kPitch:
        {
            tap = ch.dl.readLinear(d);
            const float semis = std::floor((tk * 2.0f - 1.0f) * 12.0f + (tk > 0.5f ? 0.5f : -0.5f));
            if (std::fabs(semis) < 0.5f) { fbs = softClip(ch.lp1.process(ch.hp.process(tap))); wet = tap; break; }
            const float ratio = std::pow(2.0f, clamp(semis, -12.0f, 12.0f) / 12.0f);
            const float win = 0.06f * sr;
            // the shifter adds about half a window of delay, so it listens to a tap that much earlier to keep the repeats on the beat
            ch.ps.write(ch.dl.readLinear(std::max(8.0f, d - 0.5f * win)));
            ch.psPh = wrapPhase(ch.psPh + (1.0f - ratio) / win);
            const float p2 = wrapPhase(ch.psPh + 0.5f);
            const float w1 = 0.5f - 0.5f * std::cos(kTwoPi * ch.psPh), w2 = 0.5f - 0.5f * std::cos(kTwoPi * p2);
            const float shifted = ch.ps.readLinear(ch.psPh * win + 2.0f) * w1 + ch.ps.readLinear(p2 * win + 2.0f) * w2;
            fbs = softClip(ch.lp1.process(ch.hp.process(shifted)));
            wet = tap;
            break;
        }
        case kReverse:
        {
            // True reverse delay: record one chunk of length Time while the previous chunk plays back to front.
            // Each chunk has short edge fades (no clicks) but otherwise keeps its natural shape, so a decaying note comes back as a swell.
            const int maxT = (int)ch.rv[0].size() - 8;
            if (ch.rvT <= 0) ch.rvT = clamp((int)d, 64, maxT);
            const int p = ch.rvP, T = ch.rvT, Tp = ch.rvPrevT;
            float* recb = ch.rv[ch.rvSel].data();
            const float* playb = ch.rv[1 - ch.rvSel].data();
            float rev = 0.0f, fwd = 0.0f;
            if (p < Tp)
            {
                const float F = (float)std::max(8, std::min(Tp / 4, (int)(0.012f * sr)));
                const float g = std::min(1.0f, std::min((float)p / F, (float)(Tp - 1 - p) / F));
                rev = playb[Tp - 1 - p] * g;
                fwd = playb[p] * g;
            }
            fbs = softClip(ch.lp1.process(ch.hp.process(rev)));
            recb[p] = x + 0.55f * softClip(fbs * fb / 0.55f);
            wet = rev + tz * fwd;
            if (++ch.rvP >= T) { ch.rvPrevT = T; ch.rvSel ^= 1; ch.rvP = 0; ch.rvT = clamp((int)d, 64, maxT); }
            return wet;
        }
        case kDucked:
        case kAutoVol:
        default:
            tap = ch.dl.readLinear(d);
            fbs = softClip(ch.lp1.process(ch.hp.process(tap)));
            wet = tap;
            break;
        }
        const float lim = 0.55f;                                 // keeps runaway repeats from getting louder than a moderate level
        ch.dl.write(x + lim * softClip(fbs * fb / lim));
        return wet;
    }

    Chan ch_[2];
    Smoother time_, fb_, mix_, tk_, tz_;
    float sr_ = 48000.0f, p35_ = 0.0f, p55_ = 0.0f, p63_ = 0.0f, env_ = 0.0f, duck_ = 0.0f, swell_ = 0.0f;
    bool snapNext_ = true;
};

MPC_PLUGIN_ENTRY(Echo16)
