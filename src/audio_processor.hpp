#pragma once

#include "types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace stt {

class AudioProcessor {
public:
    explicit AudioProcessor(int target_sr = 16000);

    // Загружает WAV напрямую или конвертирует любой формат (MP3/M4A/OGG/FLAC/MP4) через ffmpeg в 16кГц mono float32
    std::vector<float> load_audio(const std::string& audio_path, const PipelineCallbacks* cb = nullptr) const;

    // Читает WAV файл (PCM16 / PCM24 / PCM32 / IEEE Float32)
    static bool read_wav(const std::string& wav_path, std::vector<float>& out_samples, int& out_sr);

    // Записывает WAV файл (16-bit PCM mono)
    static bool write_wav(const std::string& wav_path, const std::vector<float>& samples, int sr);

    // RMS-нормализация громкости (target_db = -20.0 dBFS) + Peak Limiter (0.95 = -0.5 dB)
    std::vector<float> normalize_volume(const std::vector<float>& audio, float target_db = -20.0f) const;

    // Спектральное шумоподавление (Spectral Gating STFT, n_fft=1024, hop=256, prop_decrease=0.75)
    std::vector<float> denoise(const std::vector<float>& audio, float prop_decrease = 0.75f) const;

    // Генерирует 4 варианта аудиофайла (Raw, Normalized, Denoised, Denoised + Norm)
    std::vector<AudioVariant> generate_all_variants(
        const std::string& input_path,
        const std::string& output_dir,
        const PipelineCallbacks* cb = nullptr
    ) const;

    int target_sr() const { return target_sr_; }

private:
    int target_sr_;

    static std::vector<float> resample_linear(const std::vector<float>& input, int orig_sr, int dst_sr);
    static bool decode_via_ffmpeg(const std::string& input_path, const std::string& tmp_wav_path, int target_sr);
};

} // namespace stt
