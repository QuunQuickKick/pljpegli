// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Batch output safety helpers.
#pragma once

#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

namespace pl {

// Tracks input files and outputs already produced in the current batch.
// Callers can use Contains() before writing an output so a batch never
// overwrites one of its own inputs or an output produced earlier in the same
// run, even when overwrite mode is enabled.
//
// Add(), Contains() and size() are individually thread-safe. A check-then-act
// sequence (Contains() followed by writing the file and Add()) still needs
// caller-level serialization or pre-assigned output names.
class OutputReservations {
 public:
  OutputReservations() = default;
  explicit OutputReservations(const std::vector<std::wstring>& inputs);

  // Adds one path to the reserved set. Existing files are also tracked by
  // volume serial number and file index so hard links and aliases match.
  void Add(const std::wstring& path);

  // True when `path` is one of the reserved paths, either by normalized full
  // path or, when both exist, by file identity.
  bool Contains(const std::wstring& path) const;

  size_t size() const;

 private:
  struct Identity {
    unsigned long volume = 0;
    unsigned long index_high = 0;
    unsigned long index_low = 0;
  };
  struct Entry {
    std::wstring full_path;
    bool has_identity = false;
    Identity identity;
  };

  static bool ReadIdentity(const std::wstring& path, Identity* out);
  static bool SameIdentity(const Identity& a, const Identity& b);

  mutable std::mutex mutex_;
  std::vector<Entry> entries_;
};

}  // namespace pl
