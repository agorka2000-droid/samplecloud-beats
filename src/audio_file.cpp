// Decoders: dr_wav (WAV, AIFF), dr_flac, dr_mp3 (public domain / MIT-0) and stb_vorbis (public
// domain / MIT), all from memory, so paths are only handled here.

#define DR_WAV_IMPLEMENTATION
#define DR_FLAC_IMPLEMENTATION
#define DR_MP3_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#define DR_FLAC_NO_STDIO
#define DR_MP3_NO_STDIO
#include <dr_flac.h>
#include <dr_mp3.h>
#include <dr_wav.h>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4245 4456 4457 4701 4100 4189 4996 4267 4702)
#endif
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include <stb_vorbis.c>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#undef L
#undef C
#undef R

#include "audio_file.h"

#include <samplecloud/paths.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

namespace scbeats
{

namespace
{
/// Interleaved frames into 1 or 2 channels (more are folded into stereo).
AudioPtr FromInterleaved(const float* data, size_t frames, int channels, double rate)
{
    if (!data || frames == 0 || channels <= 0 || rate <= 0) return nullptr;
    auto buf = std::make_shared<AudioBuffer>();
    buf->sampleRate = rate;
    const int outCh = channels >= 2 ? 2 : 1;
    buf->channels.assign(size_t(outCh), std::vector<float>(frames));
    for (size_t f = 0; f < frames; ++f)
    {
        const float* fr = data + f * size_t(channels);
        if (channels <= 2)
        {
            for (int c = 0; c < outCh; ++c) buf->channels[size_t(c)][f] = fr[c];
        }
        else
        {
            // odd channels left, even right
            float l = 0, r = 0;
            for (int c = 0; c < channels; ++c) (c % 2 ? r : l) += fr[c];
            const float k = 2.0f / float(channels);
            buf->channels[0][f] = l * k;
            buf->channels[1][f] = r * k;
        }
    }
    // identical channels are mono
    if (outCh == 2 && buf->channels[0] == buf->channels[1]) buf->channels.pop_back();
    return buf;
}

bool StartsWith(const unsigned char* p, size_t n, const char* sig)
{
    const size_t k = std::strlen(sig);
    return n >= k && std::memcmp(p, sig, k) == 0;
}
} // namespace

AudioPtr DecodeAudioMemory(const void* data, size_t size, std::string& error)
{
    const auto* p = static_cast<const unsigned char*>(data);
    if (!p || size < 12)
    {
        error = "the file is empty";
        return nullptr;
    }
    // FLAC
    if (StartsWith(p, size, "fLaC"))
    {
        unsigned int ch = 0, rate = 0;
        drflac_uint64 frames = 0;
        float* pcm = drflac_open_memory_and_read_pcm_frames_f32(p, size, &ch, &rate, &frames, nullptr);
        AudioPtr out = FromInterleaved(pcm, size_t(frames), int(ch), double(rate));
        drflac_free(pcm, nullptr);
        if (!out) error = "could not decode the FLAC file";
        return out;
    }
    // Ogg Vorbis
    if (StartsWith(p, size, "OggS"))
    {
        int ch = 0, rate = 0;
        short* pcm = nullptr;
        const int frames = stb_vorbis_decode_memory(p, int(size), &ch, &rate, &pcm);
        AudioPtr out;
        if (frames > 0 && pcm)
        {
            std::vector<float> f(size_t(frames) * size_t(ch));
            for (size_t i = 0; i < f.size(); ++i) f[i] = float(pcm[i]) / 32768.0f;
            out = FromInterleaved(f.data(), size_t(frames), ch, double(rate));
        }
        std::free(pcm);
        if (!out) error = "could not decode the Ogg file (Vorbis only)";
        return out;
    }
    // WAV, RF64, Wave64, AIFF
    if (StartsWith(p, size, "RIFF") || StartsWith(p, size, "RF64") || StartsWith(p, size, "riff") || StartsWith(p, size, "FORM"))
    {
        unsigned int ch = 0, rate = 0;
        drwav_uint64 frames = 0;
        float* pcm = drwav_open_memory_and_read_pcm_frames_f32(p, size, &ch, &rate, &frames, nullptr);
        AudioPtr out = FromInterleaved(pcm, size_t(frames), int(ch), double(rate));
        drwav_free(pcm, nullptr);
        if (!out) error = "could not decode the WAV or AIFF file";
        return out;
    }
    // MP3 (with or without an ID3 tag)
    {
        drmp3_config cfg{};
        drmp3_uint64 frames = 0;
        float* pcm = drmp3_open_memory_and_read_pcm_frames_f32(p, size, &cfg, &frames, nullptr);
        AudioPtr out = FromInterleaved(pcm, size_t(frames), int(cfg.channels), double(cfg.sampleRate));
        drmp3_free(pcm, nullptr);
        if (out) return out;
    }
    error = "not an audio file this plugin can read (WAV, AIFF, FLAC, MP3, Ogg Vorbis)";
    return nullptr;
}

AudioPtr DecodeAudioFile(const std::string& utf8Path, std::string& error)
{
    std::ifstream f(samplecloud::PathFromUtf8(utf8Path), std::ios::binary | std::ios::ate);
    if (!f)
    {
        error = "the file is not there";
        return nullptr;
    }
    const std::streamoff size = f.tellg();
    if (size <= 0 || size > (std::streamoff(1) << 31))
    {
        error = size <= 0 ? "the file is empty" : "the file is too large";
        return nullptr;
    }
    std::vector<unsigned char> fileBytes(static_cast<size_t>(size));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(fileBytes.data()), size))
    {
        error = "could not read the file";
        return nullptr;
    }
    return DecodeAudioMemory(fileBytes.data(), fileBytes.size(), error);
}

bool IsAudioFileName(const std::string& name)
{
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string e = name.substr(dot + 1);
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return e == "wav" || e == "wave" || e == "aif" || e == "aiff" || e == "flac" || e == "mp3" || e == "ogg";
}

bool WriteWavFloat(const std::string& utf8Path, const AudioBuffer& buffer)
{
    const int ch = buffer.Channels();
    if (ch == 0) return false;
    std::ofstream f(samplecloud::PathFromUtf8(utf8Path), std::ios::binary);
    if (!f) return false;
    const uint32_t frames = uint32_t(buffer.Frames());
    const uint32_t dataBytes = frames * uint32_t(ch) * 4;
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("RIFF", 4);
    u32(36 + dataBytes);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(3); // IEEE float
    u16(uint16_t(ch));
    u32(uint32_t(buffer.sampleRate));
    u32(uint32_t(buffer.sampleRate) * uint32_t(ch) * 4);
    u16(uint16_t(ch * 4));
    u16(32);
    f.write("data", 4);
    u32(dataBytes);
    for (uint32_t i = 0; i < frames; ++i)
        for (int c = 0; c < ch; ++c) f.write(reinterpret_cast<const char*>(&buffer.channels[size_t(c)][i]), 4);
    return bool(f);
}

} // namespace scbeats
