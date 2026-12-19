#include "audio_processor.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <stdexcept>

namespace fs = std::filesystem;

namespace stt {

namespace {

constexpr double kPi = 3.14159265358979323846;

uint16_t read_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void write_u16_le(std::ofstream& out, uint16_t v) {
    char b[2] = {
        static_cast<char>(v & 0xFF),
        static_cast<char>((v >> 8) & 0xFF)
    };
    out.write(b, 2);
}

void write_u32_le(std::ofstream& out, uint32_t v) {
    char b[4] = {
        static_cast<char>(v & 0xFF),
        static_cast<char>((v >> 8) & 0xFF),
        static_cast<char>((v >> 16) & 0xFF),
        static_cast<char>((v >> 24) & 0xFF)
    };
    out.write(b, 4);
}

std::string shell_quote(const std::string& s) {
#ifdef _WIN32
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
#else
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out.push_back(c);
        }
    }
    out.push_back('\'');
    return out;
#endif
}

// Итеративный Radix-2 Cooley-Tukey FFT / IFFT
void fft_inplace(std::vector<std::complex<double>>& a, bool inverse) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(a[i], a[j]);
        }
    }

    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = 2.0 * kPi / static_cast<double>(len) * (inverse ? 1.0 : -1.0);
        std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) {
                std::complex<double> u = a[i + j];
                std::complex<double> v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }

    if (inverse) {
        const double inv_n = 1.0 / static_cast<double>(n);
        for (auto& x : a) {
            x *= inv_n;
        }
    }
}

} // namespace

AudioProcessor::AudioProcessor(int target_sr) : target_sr_(target_sr) {}

bool AudioProcessor::read_wav(const std::string& wav_path, std::vector<float>& out_samples, int& out_sr) {
    std::ifstream in(wav_path, std::ios::binary);
    if (!in) {
        return false;
    }

    uint8_t header[12];
    if (!in.read(reinterpret_cast<char*>(header), 12)) {
        return false;
    }
    if (std::memcmp(header, "RIFF", 4) != 0 || std::memcmp(header + 8, "WAVE", 4) != 0) {
        return false;
    }

    uint16_t audio_format = 0;
    uint16_t num_channels = 0;
    uint32_t sample_rate = 0;
    uint16_t bits_per_sample = 0;
    bool has_fmt = false;
    std::vector<uint8_t> raw_data;

    while (in.good()) {
        uint8_t chunk_hdr[8];
        if (!in.read(reinterpret_cast<char*>(chunk_hdr), 8)) {
            break;
        }
        uint32_t chunk_size = read_u32_le(chunk_hdr + 4);
        if (std::memcmp(chunk_hdr, "fmt ", 4) == 0 && chunk_size >= 16) {
            std::vector<uint8_t> fmt(chunk_size);
            if (!in.read(reinterpret_cast<char*>(fmt.data()), chunk_size)) {
                return false;
            }
            audio_format = read_u16_le(fmt.data() + 0);
            num_channels = read_u16_le(fmt.data() + 2);
            sample_rate = read_u32_le(fmt.data() + 4);
            bits_per_sample = read_u16_le(fmt.data() + 14);
            has_fmt = true;
        } else if (std::memcmp(chunk_hdr, "data", 4) == 0) {
            raw_data.resize(chunk_size);
            if (!in.read(reinterpret_cast<char*>(raw_data.data()), chunk_size)) {
                raw_data.resize(static_cast<size_t>(in.gcount()));
            }
        } else {
            in.seekg(chunk_size, std::ios::cur);
        }
        if (chunk_size & 1) {
            in.seekg(1, std::ios::cur);
        }
    }

    if (!has_fmt || raw_data.empty() || num_channels == 0 || sample_rate == 0) {
        return false;
    }

    const size_t bytes_per_sample = bits_per_sample / 8;
    if (bytes_per_sample == 0) {
        return false;
    }

    const size_t frame_size = bytes_per_sample * num_channels;
    const size_t num_frames = raw_data.size() / frame_size;
    out_samples.assign(num_frames, 0.0f);
    out_sr = static_cast<int>(sample_rate);

    const uint8_t* ptr = raw_data.data();
    for (size_t i = 0; i < num_frames; ++i) {
        double mono_sum = 0.0;
        for (uint16_t ch = 0; ch < num_channels; ++ch) {
            const uint8_t* sp = ptr + (i * num_channels + ch) * bytes_per_sample;
            double sample = 0.0;
            if (audio_format == 1) { // PCM
                if (bits_per_sample == 16) {
                    int16_t v = static_cast<int16_t>(read_u16_le(sp));
                    sample = static_cast<double>(v) / 32768.0;
                } else if (bits_per_sample == 24) {
                    int32_t v = (static_cast<int32_t>(sp[0])) |
                                (static_cast<int32_t>(sp[1]) << 8) |
                                (static_cast<int32_t>(sp[2]) << 16);
                    if (v & 0x800000) v |= ~0xFFFFFF;
                    sample = static_cast<double>(v) / 8388608.0;
                } else if (bits_per_sample == 32) {
                    int32_t v = static_cast<int32_t>(read_u32_le(sp));
                    sample = static_cast<double>(v) / 2147483648.0;
                } else if (bits_per_sample == 8) {
                    sample = (static_cast<double>(sp[0]) - 128.0) / 128.0;
                } else {
                    return false;
                }
            } else if (audio_format == 3 && bits_per_sample == 32) { // IEEE float
                float fv = 0.0f;
                std::memcpy(&fv, sp, sizeof(float));
                sample = static_cast<double>(fv);
            } else {
                return false;
            }
            mono_sum += sample;
        }
        out_samples[i] = static_cast<float>(mono_sum / static_cast<double>(num_channels));
    }

    return true;
}

bool AudioProcessor::write_wav(const std::string& wav_path, const std::vector<float>& samples, int sr) {
    std::ofstream out(wav_path, std::ios::binary);
    if (!out) {
        return false;
    }

    const uint16_t num_channels = 1;
    const uint16_t bits_per_sample = 16;
    const uint32_t byte_rate = static_cast<uint32_t>(sr) * num_channels * (bits_per_sample / 8);
    const uint16_t block_align = num_channels * (bits_per_sample / 8);
    const uint32_t data_size = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
    const uint32_t chunk_size = 36 + data_size;

    out.write("RIFF", 4);
    write_u32_le(out, chunk_size);
    out.write("WAVE", 4);

    out.write("fmt ", 4);
    write_u32_le(out, 16);
    write_u16_le(out, 1); // PCM
    write_u16_le(out, num_channels);
    write_u32_le(out, static_cast<uint32_t>(sr));
    write_u32_le(out, byte_rate);
    write_u16_le(out, block_align);
    write_u16_le(out, bits_per_sample);

    out.write("data", 4);
    write_u32_le(out, data_size);

    std::vector<int16_t> pcm(samples.size());
    for (size_t i = 0; i < samples.size(); ++i) {
        float clamped = std::clamp(samples[i], -1.0f, 1.0f);
        pcm[i] = static_cast<int16_t>(std::lrint(clamped * 32767.0f));
    }
    out.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(data_size));
    return out.good();
}

std::vector<float> AudioProcessor::resample_linear(const std::vector<float>& input, int orig_sr, int dst_sr) {
    if (input.empty() || orig_sr == dst_sr || orig_sr <= 0) {
        return input;
    }
    const double ratio = static_cast<double>(dst_sr) / static_cast<double>(orig_sr);
    const size_t dst_len = std::max<size_t>(1, static_cast<size_t>(std::llround(input.size() * ratio)));
    std::vector<float> out(dst_len);

    for (size_t i = 0; i < dst_len; ++i) {
        double src_pos = static_cast<double>(i) / ratio;
        size_t idx0 = static_cast<size_t>(src_pos);
        if (idx0 >= input.size() - 1) {
            out[i] = input.back();
        } else {
            double frac = src_pos - static_cast<double>(idx0);
            out[i] = static_cast<float>(input[idx0] * (1.0 - frac) + input[idx0 + 1] * frac);
        }
    }
    return out;
}

bool AudioProcessor::decode_via_ffmpeg(const std::string& input_path, const std::string& tmp_wav_path, int target_sr) {
#ifdef _WIN32
    const char* null_redir = " 2>NUL";
#else
    const char* null_redir = " 2>/dev/null";
#endif
    std::string cmd = "ffmpeg -y -v error -i " + shell_quote(input_path) +
                      " -ac 1 -ar " + std::to_string(target_sr) +
                      " -c:a pcm_s16le " + shell_quote(tmp_wav_path) + null_redir;
    int rc = std::system(cmd.c_str());
    return rc == 0 && fs::exists(tmp_wav_path);
}

std::vector<float> AudioProcessor::load_audio(const std::string& audio_path, const PipelineCallbacks* cb) const {
    if (!fs::exists(audio_path)) {
        throw std::runtime_error("Аудиофайл не найден: " + audio_path);
    }

    std::vector<float> samples;
    int sr = 0;
    if (read_wav(audio_path, samples, sr)) {
        if (sr != target_sr_) {
            if (cb) {
                cb->log("[Аудио процессор] Ресемплинг WAV " + std::to_string(sr) + " Гц -> " +
                        std::to_string(target_sr_) + " Гц...");
            }
            samples = resample_linear(samples, sr, target_sr_);
        }
        return samples;
    }

    // Fallback через ffmpeg для MP3, M4A, OGG, FLAC, MP4 и др.
    if (cb) {
        cb->log("[Аудио процессор] Конвертация входного файла через ffmpeg в 16 кГц моно WAV...");
    }
    fs::path tmp_wav = fs::temp_directory_path() / ("stt_cpp_decode_" + std::to_string(std::rand()) + ".wav");
    if (!decode_via_ffmpeg(audio_path, tmp_wav.string(), target_sr_)) {
        throw std::runtime_error("Не удалось декодировать аудиофайл (WAV парсер и ffmpeg вернули ошибку): " + audio_path);
    }

    bool ok = read_wav(tmp_wav.string(), samples, sr);
    std::error_code ec;
    fs::remove(tmp_wav, ec);
    if (!ok) {
        throw std::runtime_error("Не удалось прочитать временный WAV после ffmpeg.");
    }
    return samples;
}

std::vector<float> AudioProcessor::normalize_volume(const std::vector<float>& audio, float target_db) const {
    if (audio.empty()) {
        return {};
    }

    double sum_sq = 0.0;
    for (float s : audio) {
        sum_sq += static_cast<double>(s) * static_cast<double>(s);
    }
    double rms = std::sqrt(sum_sq / static_cast<double>(audio.size()));
    if (rms < 1e-7) {
        return audio;
    }

    double target_rms = std::pow(10.0, static_cast<double>(target_db) / 20.0);
    double gain = target_rms / rms;

    std::vector<float> normalized(audio.size());
    float peak = 0.0f;
    for (size_t i = 0; i < audio.size(); ++i) {
        float v = static_cast<float>(audio[i] * gain);
        normalized[i] = v;
        float av = std::fabs(v);
        if (av > peak) {
            peak = av;
        }
    }

    // Защита от перегрузки / клиппинга (пик не выше 0.95 = -0.5 dB)
    if (peak > 0.95f) {
        float scale = 0.95f / peak;
        for (float& v : normalized) {
            v *= scale;
        }
    }
    return normalized;
}

std::vector<float> AudioProcessor::denoise(const std::vector<float>& audio, float prop_decrease) const {
    constexpr size_t kNfft = 1024;
    constexpr size_t kHop = 256;
    constexpr size_t kBins = kNfft / 2 + 1;

    if (audio.size() < kNfft) {
        return audio;
    }

    // Окно Ханна
    std::vector<double> window(kNfft);
    for (size_t i = 0; i < kNfft; ++i) {
        window[i] = 0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(kNfft)));
    }

    const size_t num_frames = (audio.size() - kNfft) / kHop + 1;
    std::vector<std::vector<std::complex<double>>> stft(num_frames, std::vector<std::complex<double>>(kNfft));
    std::vector<std::vector<double>> mag(num_frames, std::vector<double>(kBins, 0.0));

    // 1. Прямое STFT
    for (size_t f = 0; f < num_frames; ++f) {
        size_t offset = f * kHop;
        for (size_t i = 0; i < kNfft; ++i) {
            stft[f][i] = std::complex<double>(static_cast<double>(audio[offset + i]) * window[i], 0.0);
        }
        fft_inplace(stft[f], false);
        for (size_t b = 0; b < kBins; ++b) {
            mag[f][b] = std::abs(stft[f][b]);
        }
    }

    // 2. Оценка нестационарного профиля шума по каждому частотному бину (20-й перцентиль + локальное сглаживание)
    std::vector<double> noise_floor(kBins, 0.0);
    std::vector<double> noise_std(kBins, 0.0);
    std::vector<double> bin_vals(num_frames);

    for (size_t b = 0; b < kBins; ++b) {
        for (size_t f = 0; f < num_frames; ++f) {
            bin_vals[f] = mag[f][b];
        }
        std::sort(bin_vals.begin(), bin_vals.end());
        size_t q20_idx = std::min(num_frames - 1, static_cast<size_t>(num_frames * 0.20));
        size_t q50_idx = std::min(num_frames - 1, static_cast<size_t>(num_frames * 0.50));
        noise_floor[b] = bin_vals[q20_idx];
        // Устойчивая оценка разброса шума (IQR-подобная)
        noise_std[b] = std::max(1e-9, bin_vals[q50_idx] - bin_vals[q20_idx]);
    }

    // 3. Мягкий спектральный гейтинг (Spectral Gating с плавным сглаживанием маски по времени)
    std::vector<std::vector<double>> mask(num_frames, std::vector<double>(kBins, 1.0));
    constexpr double kThresholdScale = 1.5;

    for (size_t f = 0; f < num_frames; ++f) {
        for (size_t b = 0; b < kBins; ++b) {
            double thresh = noise_floor[b] + kThresholdScale * noise_std[b];
            double m = mag[f][b];
            // Плавный сигмоидальный гейт, чтобы избежать «музыкального шума» и эффекта «из-под воды»
            double ratio = (m - thresh) / (noise_std[b] + 1e-9);
            double sig = 1.0 / (1.0 + std::exp(-2.0 * ratio));
            mask[f][b] = 1.0 - static_cast<double>(prop_decrease) * (1.0 - sig);
        }
    }

    // Временное сглаживание маски (3-точечный фильтр)
    std::vector<std::vector<double>> smooth_mask = mask;
    for (size_t f = 1; f + 1 < num_frames; ++f) {
        for (size_t b = 0; b < kBins; ++b) {
            smooth_mask[f][b] = 0.25 * mask[f - 1][b] + 0.50 * mask[f][b] + 0.25 * mask[f + 1][b];
        }
    }

    // 4. Применение маски и обратное STFT (Overlap-Add)
    std::vector<double> out_acc(audio.size(), 0.0);
    std::vector<double> win_acc(audio.size(), 0.0);

    for (size_t f = 0; f < num_frames; ++f) {
        stft[f][0] *= smooth_mask[f][0];
        stft[f][kNfft / 2] *= smooth_mask[f][kNfft / 2];
        for (size_t b = 1; b < kNfft / 2; ++b) {
            double g = smooth_mask[f][b];
            stft[f][b] *= g;
            stft[f][kNfft - b] *= g;
        }

        fft_inplace(stft[f], true);

        size_t offset = f * kHop;
        for (size_t i = 0; i < kNfft; ++i) {
            out_acc[offset + i] += stft[f][i].real() * window[i];
            win_acc[offset + i] += window[i] * window[i];
        }
    }

    std::vector<float> denoised(audio.size(), 0.0f);
    for (size_t i = 0; i < audio.size(); ++i) {
        if (win_acc[i] > 1e-8) {
            denoised[i] = static_cast<float>(std::clamp(out_acc[i] / win_acc[i], -1.0, 1.0));
        } else {
            denoised[i] = audio[i];
        }
    }
    return denoised;
}

std::vector<AudioVariant> AudioProcessor::generate_all_variants(
    const std::string& input_path,
    const std::string& output_dir,
    const PipelineCallbacks* cb
) const {
    fs::create_directories(output_dir);
    std::string base_name = fs::path(input_path).stem().string();

    if (cb) cb->log("\n[Аудио процессор] Загрузка и подготовка 4 вариантов аудиофайла...");
    std::vector<float> audio_raw = load_audio(input_path, cb);
    double duration = static_cast<double>(audio_raw.size()) / static_cast<double>(target_sr_);

    // 1. Raw
    std::string raw_path = (fs::path(output_dir) / (base_name + "_1_raw.wav")).string();
    if (!write_wav(raw_path, audio_raw, target_sr_)) {
        throw std::runtime_error("Не удалось сохранить Raw WAV: " + raw_path);
    }

    // 2. Normalized
    if (cb) cb->log("[Аудио процессор] Создание варианта с нормализацией громкости (RMS -20 dBFS + Peak Guard)...");
    std::vector<float> audio_norm = normalize_volume(audio_raw, -20.0f);
    std::string norm_path = (fs::path(output_dir) / (base_name + "_2_normalized.wav")).string();
    if (!write_wav(norm_path, audio_norm, target_sr_)) {
        throw std::runtime_error("Не удалось сохранить Normalized WAV: " + norm_path);
    }

    // 3. Denoised
    if (cb) cb->log("[Аудио процессор] Создание варианта со спектральным шумоподавлением (STFT Spectral Gating)...");
    std::vector<float> audio_denoised = denoise(audio_raw, 0.75f);
    std::string denoise_path = (fs::path(output_dir) / (base_name + "_3_denoised.wav")).string();
    if (!write_wav(denoise_path, audio_denoised, target_sr_)) {
        throw std::runtime_error("Не удалось сохранить Denoised WAV: " + denoise_path);
    }

    // 4. Denoised + Normalized
    if (cb) cb->log("[Аудио процессор] Создание варианта с шумоподавлением + нормализацией...");
    std::vector<float> audio_denoised_norm = normalize_volume(audio_denoised, -20.0f);
    std::string denoise_norm_path = (fs::path(output_dir) / (base_name + "_4_denoised_normalized.wav")).string();
    if (!write_wav(denoise_norm_path, audio_denoised_norm, target_sr_)) {
        throw std::runtime_error("Не удалось сохранить Denoised+Normalized WAV: " + denoise_norm_path);
    }

    if (cb) cb->log("[Аудио процессор] Все 4 варианта успешно сгенерированы (" +
                    std::to_string(static_cast<int>(duration)) + " сек).");

    return {
        {"1. Без обработки (Raw)", raw_path, duration},
        {"2. Нормализация громкости (Normalized)", norm_path, duration},
        {"3. Шумоподавление (Denoised)", denoise_path, duration},
        {"4. Шумоподавление + Нормализация (Denoised + Norm)", denoise_norm_path, duration},
    };
}

} // namespace stt
