// Copyright (c) 2026 Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocjitsu/code/patch/consan/prepare.h"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <utility>

namespace {

bool write(const std::filesystem::path &path, std::span<const uint8_t> bytes) {
  if (!std::in_range<std::streamsize>(bytes.size())) {
    return false;
  }
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));
  file.close();
  return !file.fail();
}

int run(int argc, char **argv) {
  std::vector<std::string_view> entries;
  std::filesystem::path destination;
  if (argc < 5) {
    std::cerr
        << "Usage: rj_consan_prepare ORIGINAL TARGET ENTRY NEW-DIRECTORY "
           "[--flat-policy=likely|strict] [--site-stride=N] [--site-offset=N] "
           "[--workgroup-stride=N] [--workgroup-offset=N] [--cell-stride=N] [--cell-offset=N]\n"
           "   or: rj_consan_prepare ORIGINAL TARGET NEW-DIRECTORY --entry NAME "
           "[--entry NAME] [--flat-policy=likely|strict] [--site-stride=N] [--site-offset=N] "
           "[--workgroup-stride=N] [--workgroup-offset=N] [--cell-stride=N] [--cell-offset=N]\n";
    return 2;
  }
  int index = 5;
  if (std::string_view(argv[4]) != "--entry") {
    entries.push_back(argv[3]);
    destination = argv[4];
  } else {
    destination = argv[3];
    index = 4;
    while (index + 1 < argc && std::string_view(argv[index]) == "--entry") {
      entries.push_back(argv[index + 1]);
      index += 2;
    }
  }
  rocjitsu::consan::FlatPolicy policy = rocjitsu::consan::FlatPolicy::Likely;
  rocjitsu::consan::SiteSelection selection;
  rocjitsu::consan::WorkgroupSelection workgroups;
  rocjitsu::consan::CellSelection cells;
  bool seen_cell_stride = false, seen_cell_offset = false;
  bool seen_workgroup_stride = false, seen_workgroup_offset = false;
  bool seen_policy = false, seen_stride = false, seen_offset = false;
  for (; index < argc; ++index) {
    std::string_view option(argv[index]);
    if (!seen_policy && (option == "--flat-policy=strict" || option == "--flat-policy=likely")) {
      seen_policy = true;
      if (option == "--flat-policy=strict")
        policy = rocjitsu::consan::FlatPolicy::Strict;
      continue;
    }
    uint32_t *value = nullptr;
    if (!seen_stride && option.starts_with("--site-stride=")) {
      option.remove_prefix(std::string_view("--site-stride=").size());
      seen_stride = true;
      value = &selection.stride;
    } else if (!seen_offset && option.starts_with("--site-offset=")) {
      option.remove_prefix(std::string_view("--site-offset=").size());
      seen_offset = true;
      value = &selection.offset;
    } else if (!seen_workgroup_stride && option.starts_with("--workgroup-stride=")) {
      option.remove_prefix(std::string_view("--workgroup-stride=").size());
      seen_workgroup_stride = true;
      value = &workgroups.stride;
    } else if (!seen_workgroup_offset && option.starts_with("--workgroup-offset=")) {
      option.remove_prefix(std::string_view("--workgroup-offset=").size());
      seen_workgroup_offset = true;
      value = &workgroups.offset;
    } else if (!seen_cell_stride && option.starts_with("--cell-stride=")) {
      option.remove_prefix(std::string_view("--cell-stride=").size());
      seen_cell_stride = true;
      value = &cells.stride;
    } else if (!seen_cell_offset && option.starts_with("--cell-offset=")) {
      option.remove_prefix(std::string_view("--cell-offset=").size());
      seen_cell_offset = true;
      value = &cells.offset;
    }
    if (!value) {
      std::cerr << "Unknown or repeated prepare option: " << argv[index] << '\n';
      return 2;
    }
    const char *end = option.data() + option.size();
    const std::from_chars_result parsed = std::from_chars(option.data(), end, *value);
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
      std::cerr << "Expected unsigned 32-bit selection value\n";
      return 2;
    }
  }
  const rocjitsu::consan::TargetProfile *target = rocjitsu::consan::target_profile(argv[2]);
  if (target == nullptr) {
    std::cerr << "Preparation rejected input: unsupported concrete native LDS target\n";
    return 2;
  }
  std::ifstream file(argv[1], std::ios::binary | std::ios::ate);
  const std::ifstream::pos_type position = file.tellg();
  const std::streamoff size = position;
  const rocjitsu::consan::InputLimits limits;
  if (!file || size <= 0 || !std::in_range<size_t>(size) || !std::in_range<std::streamsize>(size) ||
      std::cmp_greater(size, limits.image_bytes)) {
    std::cerr << "Cannot read bounded original code object\n";
    return 2;
  }
  std::vector<uint8_t> original(static_cast<size_t>(size));
  file.seekg(0);
  file.read(reinterpret_cast<char *>(original.data()), static_cast<std::streamsize>(size));
  if (!file) {
    std::cerr << "Short original code-object read\n";
    return 2;
  }
  rocjitsu::consan::InputError error;
  const rocjitsu::FailureOr<rocjitsu::consan::PreparedImageArtifact> artifact =
      rocjitsu::consan::prepare_image(original, *target, entries, error, policy, selection,
                                      workgroups, cells);
  if (artifact.failed()) {
    std::cerr << "Preparation rejected input: " << error.message << '\n';
    return 2;
  }
  const rocjitsu::FailureOr<std::vector<uint8_t>> facts =
      rocjitsu::consan::encode_image_facts(artifact.value().facts);
  if (facts.failed()) {
    std::cerr << "Cannot encode validated static facts\n";
    return 3;
  }
  std::error_code status;
  if (!std::filesystem::create_directory(destination, status)) {
    std::cerr << "Artifact directory must be new: "
              << (status ? status.message() : "already exists") << '\n';
    return 3;
  }
  // Incomplete writes never publish the ready marker. The runtime requires it
  // and still validates both exact image identities and the facts checksum.
  if (!write(destination / "prepared.hsaco", artifact.value().image) ||
      !write(destination / "facts.bin", facts.value()) ||
      !write(destination / "ready", rocjitsu::consan::kProducerContract)) {
    std::cerr << "Artifact write/close failed\n";
    return 3;
  }
  constexpr std::string_view kHex = "0123456789abcdef";
  std::cout << "selection_profile=";
  for (const uint8_t byte : artifact.value().facts.selection_profile) {
    std::cout << kHex[byte >> 4] << kHex[byte & 15];
  }
  std::cout << '\n';
  for (const rocjitsu::consan::ImageEntryFacts &entry : artifact.value().facts.entries) {
    std::cout << "entry=" << entry.binding.name << " key=" << entry.key
              << " disposition=" << (entry.selected ? "selected" : "native") << '\n';
    if (!entry.selected) {
      continue;
    }
    const rocjitsu::consan::Manifest &manifest = *entry.selected;
    std::cout << "prepared_bytes=" << manifest.prepared.bytes << " sites=" << manifest.sites.size()
              << " entry_offset=" << manifest.entry.prepared_entry_offset
              << " sgprs=" << manifest.entry.prepared_sgprs
              << " vgprs=" << manifest.entry.prepared_vgprs << '\n';
    for (const rocjitsu::consan::SiteFacts &site : manifest.sites) {
      std::cout << "site=" << site.id << " original=" << site.original_offset
                << " guest=" << site.prepared_guest_offset << " probe=" << site.probe_offset
                << " probe_bytes=" << site.probe_size << '\n';
    }
  }
  return 0;
}

} // namespace

int main(int argc, char **argv) { return run(argc, argv); }
