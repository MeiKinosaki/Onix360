#include "onix360/storage/guest_file_system.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

int main() {
    using namespace onix360::storage;
    int failures = 0;
    const auto check = [&](bool ok, const char* label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };
    GuestFileSystem fs;
    const std::array<std::uint8_t,5> initial{1,2,3,4,5};
    check(fs.mount_file("Game\\Content\\Data.BIN", initial),
          "mounts frontend-provided guest file");
    check(!fs.mount_file("../outside.bin", initial),
          "rejects traversal path during mount");
    check(fs.create_file("Game/Saves/Profile.DAT"),
          "creates a new guest save file within the sandbox");
    check(!fs.create_file("game/saves/profile.dat"),
          "rejects duplicate guest file creation case-insensitively");
    const auto content_entries = fs.list_directory("GAME/CONTENT");
    check(content_entries && *content_entries == std::vector<std::string>{"data.bin"},
          "lists immediate guest directory entries");
    const auto game_entries = fs.list_directory("game");
    check(game_entries && *game_entries == std::vector<std::string>{"content", "saves"},
          "lists child directories without exposing host paths");
    const auto root_entries = fs.list_directory("");
    check(root_entries && *root_entries == std::vector<std::string>{"game"},
          "lists guest filesystem root");
    const std::array<std::uint8_t,6> lazy_bytes{10,20,30,40,50,60};
    check(fs.mount_read_only_reader("Game/Content/LARGE.BIN", lazy_bytes.size(),
          [&](std::uint64_t offset, std::span<std::uint8_t> output) {
              if (offset > lazy_bytes.size() || output.size() > lazy_bytes.size() - offset)
                  return false;
              std::copy_n(lazy_bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                          output.size(), output.begin());
              return true;
          }), "mounts lazy read-only guest backing stream");
    const auto content_with_lazy = fs.list_directory("game/content");
    check(content_with_lazy && *content_with_lazy ==
          std::vector<std::string>{"data.bin", "large.bin"},
          "enumerates lazy-backed files alongside memory-backed files");
    check(!fs.mount_file("game/content/large.bin", initial),
          "does not replace an existing lazy-backed file");
    const auto lazy_handle = fs.open("GAME/CONTENT/LARGE.BIN");
    check(lazy_handle.has_value(), "opens lazy-backed guest file case-insensitively");
    std::array<std::uint8_t,3> lazy_part{};
    const auto lazy_read = fs.read(*lazy_handle, lazy_part);
    check(lazy_read && *lazy_read == 3 &&
          lazy_part == std::array<std::uint8_t,3>{10,20,30},
          "reads requested range from lazy backing stream");
    check(fs.seek(*lazy_handle, -2, GuestSeekOrigin::End),
          "seeks within lazy-backed guest file");
    std::array<std::uint8_t,4> lazy_tail{};
    const auto lazy_tail_read = fs.read(*lazy_handle, lazy_tail);
    check(lazy_tail_read && *lazy_tail_read == 2 &&
          lazy_tail[0] == 50 && lazy_tail[1] == 60,
          "reads lazy-backed tail and stops at end of file");
    check(!fs.write(*lazy_handle, initial),
          "lazy-backed guest file remains read-only");
    check(fs.close(*lazy_handle), "closes lazy-backed guest file handle");
    check(!fs.list_directory("../outside"),
          "rejects traversal in guest directory enumeration");
    check(fs.create_file("game/saves/temp.dat"),
          "creates temporary guest file for rename/delete testing");
    const auto temp_handle = fs.open("game/saves/temp.dat", GuestFileMode::ReadWrite);
    check(temp_handle.has_value(), "opens newly created guest save file");
    check(fs.rename_file("game/saves/temp.dat", "game/saves/renamed.dat"),
          "renames a guest file inside the sandbox");
    check(fs.file_size(*temp_handle).has_value(),
          "open file handle remains valid after guest rename");
    check(!fs.remove_file("game/saves/renamed.dat"),
          "refuses to remove a file while a guest handle is open");
    check(fs.close(*temp_handle) && fs.remove_file("game/saves/renamed.dat"),
          "removes guest file after its last handle is closed");
    check(!fs.open("game/saves/renamed.dat"),
          "removed guest file can no longer be opened");
    const auto read_handle = fs.open("game/content/data.bin");
    check(read_handle.has_value(), "opens mounted file case-insensitively");
    std::array<std::uint8_t,3> first{};
    const auto read = fs.read(*read_handle, first);
    check(read && *read == 3 && first == std::array<std::uint8_t,3>{1,2,3},
          "reads bounded bytes and advances file cursor");
    check(fs.file_position(*read_handle)==3U,
          "reports current byte offset for an open guest file");
    check(!fs.file_position(0xFFFFFFFFU),
          "rejects position query for an unknown guest handle");
    check(fs.seek(*read_handle,-2,GuestSeekOrigin::End),
          "seeks relative to end without signed overflow");
    std::array<std::uint8_t,4> tail{};
    const auto tail_read=fs.read(*read_handle,tail);
    check(tail_read && *tail_read==2 && tail[0]==4 && tail[1]==5,
          "reads final bytes and reports short read at EOF");
    check(!fs.write(*read_handle,initial),
          "read-only handle rejects writes");
    check(fs.file_position(*read_handle)==5U,
          "reports cursor after short read at end of file");
    check(fs.close(*read_handle) && !fs.close(*read_handle),
          "closes handle exactly once");

    const auto write_handle=fs.open("GAME/CONTENT/DATA.BIN",GuestFileMode::ReadWrite);
    check(write_handle.has_value(),"opens file in sandboxed read-write mode");
    const std::array<std::uint8_t,2> patch{9,8};
    check(fs.seek(*write_handle,1,GuestSeekOrigin::Begin) &&
          fs.write(*write_handle,patch)==2,
          "writes bounded data at selected file offset");
    check(fs.seek(*write_handle,0,GuestSeekOrigin::Begin),"rewinds writable file");
    std::array<std::uint8_t,5> updated{};
    check(fs.read(*write_handle,updated)==5 &&
          updated==std::array<std::uint8_t,5>{1,9,8,4,5},
          "readback observes guest file modifications");
    check(!fs.seek(*write_handle,-10,GuestSeekOrigin::Begin),
          "rejects seek before beginning of file");
    check(!fs.seek(*write_handle,0,static_cast<GuestSeekOrigin>(0xFF)),
          "rejects invalid guest seek origin values");
    check(fs.seek(*write_handle,(std::numeric_limits<std::int64_t>::max)(),
                  GuestSeekOrigin::Begin) &&
          fs.file_position(*write_handle)==
              static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()),
          "supports representable large absolute file offsets");
    check(!fs.seek(*write_handle,1,GuestSeekOrigin::Current),
          "rejects cursor addition that overflows signed file-offset range");
    check(!fs.seek(*write_handle,(std::numeric_limits<std::int64_t>::min)(),
                   GuestSeekOrigin::Begin),
          "rejects minimum signed offset without negation overflow");
    check(fs.seek(*write_handle,100,GuestSeekOrigin::Begin) &&
          fs.read(*write_handle,updated)==0,
          "read after seeking beyond EOF safely returns zero bytes");
    check(fs.file_size(*write_handle)==5 && fs.open_handle_count()==1,
          "reports file size and open handle count");
    check(!fs.open("../../escape",GuestFileMode::ReadWrite),
          "rejects traversal path during open");
    return failures==0?EXIT_SUCCESS:EXIT_FAILURE;
}
