#pragma once

#include <cstdint>
#include <string>

namespace mb {

// Names of makers as people know them, from what the parts report about themselves. Only parts with a chip
// that answers can be named; an empty result means the machine does not tell.

// "Crucial Technology" -> "Crucial". Placeholders such as "Unknown" and bare number codes give an empty string.
std::string short_maker(const std::string& reported);

// "ASUSTeK COMPUTER INC. PRIME B650M-R" -> "ASUS PRIME B650M-R"; empty when the board gives no name
std::string short_board_name(const std::string& reported);

// The chipset is part of most desktop board names: "PRIME B650M-R" -> "AMD B650". Empty when it is not.
std::string chipset_from_board(const std::string& board_name);

struct DriveMaker {
    std::string name;       // Empty when unknown
    bool from_code = false; // The model does not spell the maker, its part number gives it away
};
DriveMaker drive_maker(const std::string& model);
std::string drive_title(const std::string& model); // The model, with the maker in front if it is not spelled there

// Codec behind the board's audio plugs, from its HD Audio ids. Empty for the audio part of a graphics card.
std::string audio_codec_name(uint32_t vendor, uint32_t device);
// Reads "HDAUDIO\FUNC_01&VEN_10EC&DEV_0897&..."
std::string audio_codec_from_pnp(const std::string& pnp_id);

// Maker of a graphics card from the subsystem vendor its PCI entry names. Empty for numbers not in the table.
std::string card_maker_from_pci(uint32_t subsystem_vendor);
// Reads "PCI\VEN_10DE&DEV_2F04&SUBSYS_89E61043&REV_A1"
std::string card_maker_from_pnp(const std::string& pnp_id);

bool is_wireless_name(const std::string& adapter);

} // namespace mb
