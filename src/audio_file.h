#pragma once
// Decoded sounds: WAV, AIFF, FLAC, MP3 and Ogg Vorbis into float channels.

#include <memory>
#include <string>
#include <vector>

namespace scbeats
{

/// A sound in memory: 1 or 2 channels of float samples at its own rate. Immutable once made, so
/// the audio thread may read it while other threads hold it too.
struct AudioBuffer
{
    std::vector<std::vector<float>> channels; ///< 1 or 2, all the same length
    double sampleRate = 48000;

    size_t Frames() const { return channels.empty() ? 0 : channels[0].size(); }
    int Channels() const { return int(channels.size()); }
    double Seconds() const { return sampleRate > 0 ? double(Frames()) / sampleRate : 0; }
};

using AudioPtr = std::shared_ptr<const AudioBuffer>;

/// Decodes a file (by its contents, any of the formats); more than 2 channels are mixed to stereo.
/// Preserve stereo for rendered instruments: mono and dual mono have different
/// panning laws, so folding them on project reload would change the gain.
/// Returns nullptr and sets error on failure.
AudioPtr DecodeAudioFile(const std::string& utf8Path, std::string& error, bool preserveStereo = false);
/// The same from bytes in memory.
AudioPtr DecodeAudioMemory(const void* data, size_t size, std::string& error, bool preserveStereo = false);

/// Whether a file name looks like audio this plugin can read.
bool IsAudioFileName(const std::string& name);

/// Writes a 32-bit float WAV (tests and tools).
bool WriteWavFloat(const std::string& utf8Path, const AudioBuffer& buffer);

/// How a sound is written for other programs (dragged out of the plugin).
struct FileFormat
{
    bool aiff = false; ///< AIFF instead of WAV
    int bits = 24;     ///< 16 or 24; 32 = float (WAV only)
};
/// A loop's tempo, written into a WAV's "acid" chunk (read by many DAWs); bpm 0 = none.
struct LoopInfo
{
    double bpm = 0;
    int beats = 0;
};
/// Writes a WAV or AIFF; false if the file could not be written.
bool WriteAudioFile(const std::string& utf8Path, const AudioBuffer& buffer, const FileFormat& format, const LoopInfo& loop = {});

} // namespace scbeats
