#pragma once
// DMSpeaks audio I/O (shell stage): RIFF WAV read/write (PCM 16/24/32-int and
// 32-float, mono/stereo) + linear resample. No external deps. AUDIT: extend to
// Vorbis/OGG (legacy truncated-take repair) and add soxr-quality resampling later.
#include <string>
#include <vector>
#include <cstdint>

namespace dm {

struct WavAudio {
  std::vector<double> left, right;  // right empty => mono
  std::uint32_t sample_rate = 0;
  std::uint16_t channels = 0;
};

// Throws std::invalid_argument on malformed/unsupported WAV.
WavAudio wav_read(const std::string& path);
WavAudio wav_read_bytes(const std::string& data);
void wav_write(const std::string& path, const WavAudio& audio);  // 16-bit PCM out

// Linear resample; returns a copy resampled to target_rate.
std::vector<double> resample_linear(const std::vector<double>& samples,
                                     std::uint32_t from_rate, std::uint32_t to_rate);

}  // namespace dm
