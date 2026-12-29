#pragma once

#include <string>

namespace mb {

// Folder for files the app keeps between starts, UTF-8. Empty when the system names none.
std::string app_data_dir();

// The short tour comes by itself only once
bool tour_seen();
void mark_tour_seen();

} // namespace mb
