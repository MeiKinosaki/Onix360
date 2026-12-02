#pragma once
#include "onix360/state/state_file.hpp"
#include <cstdio>
#include <filesystem>
#include <string>
#include <cwctype>
#include <cstdint>
#include <vector>
#include <atomic>
#include <chrono>
namespace onix360::state {
class StateSlots {
public:
 static constexpr unsigned kSlotCount=10;
 explicit StateSlots(std::filesystem::path directory):directory_(std::move(directory)){}
 static std::filesystem::path game_directory(const std::filesystem::path& root,
                                               const std::filesystem::path& game_path) {
  const auto normalized = game_path.lexically_normal().wstring();
  std::uint64_t hash = 1469598103934665603ull;
  for (wchar_t ch : normalized) {
   hash ^= static_cast<std::uint64_t>(std::towlower(ch));
   hash *= 1099511628211ull;
  }
  return root / (game_path.stem().wstring() + L"-" + std::to_wstring(hash));
 }
 static StateSlots for_game(const std::filesystem::path& root,
                            const std::filesystem::path& game_path) {
  return StateSlots(game_directory(root, game_path));
 }
 static bool valid_slot(unsigned slot) noexcept{return slot<kSlotCount;}
 std::filesystem::path path_for(unsigned slot)const{return directory_/("slot_"+std::to_string(slot)+".onix360");}
 std::vector<unsigned> occupied_slots()const{
  std::vector<unsigned> result;
  for(unsigned slot=0;slot<kSlotCount;++slot)if(exists(slot))result.push_back(slot);
  return result;
 }
 std::vector<unsigned> available_slots()const{
  std::vector<unsigned> result;
  for(unsigned slot=0;slot<kSlotCount;++slot)if(!exists(slot))result.push_back(slot);
  return result;
 }
 bool exists(unsigned slot)const{return valid_slot(slot)&&std::filesystem::is_regular_file(path_for(slot));}
 bool save(unsigned slot,const Snapshot& snapshot,std::string* error=nullptr)const{
  if(!valid_slot(slot))return fail(error,"save-state slot is out of range");
  std::error_code ec;std::filesystem::create_directories(directory_,ec);
  if(ec)return fail(error,"cannot create save-state directory");
  auto target=path_for(slot);
  static std::atomic<std::uint64_t> sequence{0};
  const auto stamp=static_cast<std::uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
  const auto suffix=std::to_string(stamp)+"-"+std::to_string(
      sequence.fetch_add(1,std::memory_order_relaxed));
  auto temporary=target;temporary += ".tmp."+suffix;
  auto backup=target;backup += ".bak."+suffix;
  if(!StateFile::save(temporary.string(),snapshot,error)){
   std::error_code ignored;std::filesystem::remove(temporary,ignored);return false;
  }

  // On filesystems that support replacement rename, this is a single
  // filesystem operation. Windows commonly requires moving the old target
  // aside first; retain it until the new file is in place so a failed
  // replacement can restore the previous save.
  std::filesystem::rename(temporary,target,ec);
  if(ec){
   ec.clear();
   const bool target_exists=std::filesystem::exists(target,ec);
   if(ec||!target_exists){
    std::error_code ignored;std::filesystem::remove(temporary,ignored);
    return fail(error,"cannot finalize save-state slot");
   }
   ec.clear();
   std::filesystem::rename(target,backup,ec);
   if(ec){
    std::error_code ignored;std::filesystem::remove(temporary,ignored);
    return fail(error,"cannot preserve previous save-state slot");
   }
   std::filesystem::rename(temporary,target,ec);
   if(ec){
    std::error_code restore_error;
    std::filesystem::rename(backup,target,restore_error);
    std::error_code ignored;std::filesystem::remove(temporary,ignored);
    if(restore_error)return fail(error,"save failed and previous slot remains in backup file");
    return fail(error,"cannot finalize save-state slot; previous save was restored");
   }
   std::error_code ignored;std::filesystem::remove(backup,ignored);
  }
  if(error)error->clear();return true;
 }
 bool load(unsigned slot,Snapshot& destination,std::string* error=nullptr)const{
  if(!valid_slot(slot))return fail(error,"save-state slot is out of range");
  if(!exists(slot))return fail(error,"save-state slot is empty");
  return StateFile::load(path_for(slot).string(),destination,error);
 }
 bool erase(unsigned slot,std::string* error=nullptr)const{
  if(!valid_slot(slot))return fail(error,"save-state slot is out of range");
  std::error_code ec;bool removed=std::filesystem::remove(path_for(slot),ec);
  if(ec)return fail(error,"cannot delete save-state slot");
  if(!removed)return fail(error,"save-state slot is empty");
  if(error)error->clear();return true;
 }
private:
 static bool fail(std::string* error,const char* message){if(error)*error=message;return false;}
 std::filesystem::path directory_;
};
}