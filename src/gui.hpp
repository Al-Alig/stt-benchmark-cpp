#pragma once

#include "types.hpp"

namespace stt {

// Запуск графического интерфейса GTK3
int run_gui(int argc, char** argv, const BenchmarkConfig& initial_cfg);

} // namespace stt
