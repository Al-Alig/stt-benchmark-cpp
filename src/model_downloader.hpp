#pragma once

#include "types.hpp"

#include <string>
#include <vector>

namespace stt {

struct ModelFileSpec {
    std::string url;
    std::string relative_dest; // путь относительно cache_dir
};

struct ModelCatalogEntry {
    std::string id;           // "sber_ctc", "sber_rnnt", "whisper_turbo", "whisper_ru", "qwen_1_5b", "qwen_3b"
    std::string display_name; // человекочитаемое название + примерный размер
    std::vector<ModelFileSpec> files;
};

// Возвращает каталог всех доступных для скачивания моделей
const std::vector<ModelCatalogEntry>& get_model_catalog();

// Поиск модели в каталоге по ID
const ModelCatalogEntry* find_model_in_catalog(const std::string& model_id);

// Проверяет, скачаны ли уже все файлы данной модели в cache_dir
bool is_model_downloaded(const std::string& model_id, const std::string& cache_dir);

// Скачивает указанную модель в cache_dir через curl (с поддержкой докачки -C - и атомарного .part)
bool download_model(
    const std::string& model_id,
    const std::string& cache_dir,
    const PipelineCallbacks& cb,
    std::string& err_msg
);

} // namespace stt
