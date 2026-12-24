// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace nxrt::ipc { class Service; }

namespace nxrt::services::amiibo {

using Tag = std::array<uint8_t, 540>;
using FindController = std::function<std::wstring()>;
using ScanTag = std::function<std::optional<Tag>(const std::wstring&, std::stop_token)>;

// Finds a single Switch Pro Controller on Bluetooth HID. The report mode is
// changed only while scanning, then restored before scan() returns.
std::wstring find_controller();
std::optional<Tag> scan(const std::wstring& path, std::stop_token stop);

// A dump of a figure's tag in the folder [amiibo] dir can take the figure's place (amiibo_file.cpp).
std::string chosen_file();              // [amiibo] file, empty for a real figure
std::vector<std::string> files();       // the names in the folder that have a dump's size
const char* read_file(const std::string& name, Tag& tag);   // null, or what is wrong with it: "is not ..."
void choosing();                        // the menu's list of files is on the screen: no file is read until shortly after
// find_controller and scan with the chosen file as the reader.
std::wstring find_reader();
std::optional<Tag> scan_reader(const std::wstring& path, std::stop_token stop);

// Construct the guest service with its host discovery and scan functions.
std::shared_ptr<ipc::Service> make_nfp_user(FindController find, ScanTag scan);

} // namespace nxrt::services::amiibo
