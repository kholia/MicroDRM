#include "sourcedecoders/AudioSourceDecoder.h"
#include "sourcedecoders/null_codec.h"
#include "MSC/audiosuperframe.h"
#include "dream_esp32.h"
#include <cassert>
#include <cstdio>

namespace {
unsigned parses, samples;
std::vector<unsigned> frame_order;
bool valid_frame = true;
int test_rate = 32000;
int test_frames = 4;
class TestFrame : public AudioSuperFrame {
public:
    bool parse(CVectorEx<_BINARY>& input) override {
        ++parses;
        frame_order.push_back(input[0]);
        return valid_frame;
    }
    unsigned getNumFrames() override { return valid_frame ? 3 : 0; }
    unsigned getSuperFrameDurationMilliseconds() override { return 400; }
    void getFrame(std::vector<uint8_t>& frame, uint8_t& crc, unsigned i) override {
        frame.assign(1, uint8_t(i + 1));
        crc = 0;
    }
};
class TestCodec : public NullCodec {
public:
    unsigned calls = 0;
    std::vector<unsigned> order;
    EDecError DecodeInterleavedS16(const std::vector<uint8_t>& frame, uint8_t,
        const int16_t*& pcm, int& frames, int& channels) override {
        static int16_t waveform[4096];
        for (int i = 0; i < 4096; ++i) waveform[i] = (i & 1) ? -100 : 200;
        ++calls;
        order.push_back(frame.at(0));
        pcm = waveform;
        frames = test_frames;
        channels = 1;
        return DECODER_ERROR_OK;
    }
};
class TestDecoder : public CAudioSourceDecoder {
public:
    explicit TestDecoder(TestCodec& test) : test(test) { configure(); }
    void configure() {
        CloseDecoder();
        codec = &test;
        pAudioSuperFrame = new TestFrame;
        DoNotProcessData = DoNotProcessAudDecoder = bTextMessageUsed = false;
        inputSampleRate = test_rate;
        outputSampleRate = 32000;
        iNumCorDecAudio = 0;
        iInputBlockSize = 4;
        bDoInit = false;
        directAudioUsed = false;
        directPcmPrimed = false;
        directPcmRecoveryFadeIn = false;
    }
protected:
    void InitInternal(CParameter&) override { configure(); }
private:
    TestCodec& test;
};
int sink(const int16_t*, size_t count, uint32_t rate, uint32_t channels, void*) {
    assert(rate == 32000 && channels == 2);
    samples += unsigned(count);
    return 0;
}
}

int main() {
    CParameter parameters;
    TestCodec codec;
    TestDecoder decoder(codec);
    CSingleBuffer<_BINARY> input(4);
    CSingleBuffer<_SAMPLE> output(16);
    dream_esp32_set_pcm_sink(sink, nullptr);
    input.Put(4);
    for (unsigned i = 0; i < 3; ++i) {
        decoder.BeginProcessCycle();
        assert(decoder.ProcessData(parameters, input, output));
        assert(codec.calls == i + 1 && parses == 1);
        assert(input.GetFillLevel() == 0);
        assert(!decoder.ProcessData(parameters, input, output));
        assert(codec.calls == i + 1);
    }
    assert(samples == 24 && decoder.GetNumCorDecAudio() == 3);
    assert((codec.order == std::vector<unsigned>{1, 2, 3}));
    decoder.BeginProcessCycle();
    assert(!decoder.ProcessData(parameters, input, output));

    // A configuration change cancels remaining old AUs before reinitializing.
    input.Put(4);
    decoder.BeginProcessCycle();
    assert(decoder.ProcessData(parameters, input, output) && codec.calls == 4);
    decoder.SetInitFlag();
    decoder.BeginProcessCycle();
    assert(!decoder.ProcessData(parameters, input, output) && codec.calls == 4);
    input.Put(4);
    assert(!decoder.ProcessData(parameters, input, output) && codec.calls == 4);
    decoder.BeginProcessCycle();
    assert(decoder.ProcessData(parameters, input, output) && codec.calls == 5);
    assert(parses == 3 && codec.order.back() == 1);
    decoder.PrepareForAcquisition();
    decoder.BeginProcessCycle();
    assert(!decoder.ProcessData(parameters, input, output) && codec.calls == 5);
    // Initialization gets its own cycle even when an entire SF is queued.
    decoder.SetInitFlag();
    input.Put(4);
    decoder.BeginProcessCycle();
    assert(!decoder.ProcessData(parameters, input, output));
    assert(input.GetFillLevel() == 4 && codec.calls == 5);
    assert(!decoder.ProcessData(parameters, input, output));
    decoder.BeginProcessCycle();
    assert(decoder.ProcessData(parameters, input, output) && codec.calls == 6);
    // A corrupt directory has no trusted AU count, but must preserve exactly
    // one logical frame of playback time without decoding imaginary AUs.
    decoder.configure();
    valid_frame = false;
    input.Clear();
    input.Put(4);
    const unsigned before = samples;
    decoder.BeginProcessCycle();
    assert(decoder.ProcessData(parameters, input, output));
    assert(codec.calls == 6 && samples - before == 25600);
    assert(input.GetFillLevel() == 0);
    assert(!decoder.ProcessData(parameters, input, output));
    decoder.BeginProcessCycle();
    assert(!decoder.ProcessData(parameters, input, output));
    // Three consecutive 4096-frame AUs at 38.4 kHz must produce exactly
    // 10240 stereo frames at 32 kHz, retaining the 5/6 phase across AUs.
    test_rate = 38400;
    test_frames = 4096;
    output.Init(8192);
    valid_frame = true;
    decoder.configure();
    input.Put(4);
    const unsigned before_resample = samples;
    for (unsigned i = 0; i < 3; ++i) {
        decoder.BeginProcessCycle();
        assert(decoder.ProcessData(parameters, input, output));
    }
    assert(samples - before_resample == 20480);
    // A blocked audio consumer gets the saved frame before the newer frame.
    decoder.configure();
    frame_order.clear();
    (*input.QueryWriteBuffer())[0] = 1;
    input.Put(4);
    assert(decoder.DeferInputFrame(input));
    assert(input.GetFillLevel() == 0);
    (*input.QueryWriteBuffer())[0] = 0;
    input.Put(4);
    for (int i = 0; i < 6; ++i) {
        decoder.BeginProcessCycle();
        assert(decoder.ProcessData(parameters, input, output));
        if (i < 3)
            assert(input.GetFillLevel() == 4);
    }
    assert((frame_order == std::vector<unsigned>{1, 0}));
    assert(input.GetFillLevel() == 0);
    dream_esp32_set_pcm_sink(nullptr, nullptr);
    std::puts("PASS: AU scheduling, cancellation, 400 ms concealment and streaming 38.4 -> 32 kHz conversion");
}
