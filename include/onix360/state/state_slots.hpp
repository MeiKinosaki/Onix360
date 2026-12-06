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
#include <algorithm>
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
 bool is_valid(unsigned slot)const{
  if(!exists(slot))return false;
  Snapshot snapshot;std::string ignored;
  return StateFile::load(path_for(slot).string(),snapshot,&ignored);
 }
 bool has_recoverable_backup(unsigned slot)const{
  if(!valid_slot(slot))return false;
  const auto target=path_for(slot);
  const auto prefix=target.filename().string()+".bak.";
  std::error_code ec;
  if(!std::filesystem::is_directory(directory_,ec)||ec)return false;
  for(std::filesystem::directory_iterator it(directory_,ec),end;!ec&&it!=end;it.increment(ec)){
   const auto name=it->path().filename().string();
   if(name.rfind(prefix,0)!=0)continue;
   if(!it->is_regular_file(ec)||ec)continue;
   Snapshot snapshot;std::string ignored;
   if(StateFile::load(it->path().string(),snapshot,&ignored))return true;
  }
  return false;
 }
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
   // Keep the validated backup until a later successful replacement. It is
   // the recovery point if the process stops before the new slot is trusted.
  }
  if(error)error->clear();return true;
 }
 bool load(unsigned slot,Snapshot& destination,std::string* error=nullptr)const{
  if(!valid_slot(slot))return fail(error,"save-state slot is out of range");
  const auto target=path_for(slot);
  if(StateFile::load(target.string(),destination,error))return true;
  // A backup can remain if the process stopped after moving the old slot
  // aside but before installing the replacement. Recover only a validated
  // snapshot; never promote an incomplete temporary file.
  if(!recover_backup(slot,error))return false;
  return StateFile::load(target.string(),destination,error);
 }
 bool recover(unsigned slot,std::string* error=nullptr)const{
  if(!valid_slot(slot))return fail(error,"save-state slot is out of range");
  Snapshot current;
  std::string current_error;
  if(StateFile::load(path_for(slot).string(),current,&current_error)){
   if(error)error->clear();return true;
  }
  if(!recover_backup(slot,error))return false;
  Snapshot recovered;
  return StateFile::load(path_for(slot).string(),recovered,error);
 }
 bool erase(unsigned slot,std::string* error=nullptr)const{
  if(!valid_slot(slot))return fail(error,"save-state slot is out of range");
  const auto target=path_for(slot);
  const auto backup_prefix=target.filename().string()+".bak.";
  std::error_code ec;
  bool removed=std::filesystem::remove(target,ec);
  if(ec)return fail(error,"cannot delete save-state slot");
  if(!std::filesystem::exists(directory_,ec)||ec)
   return fail(error,"cannot inspect save-state directory");
  for(std::filesystem::directory_iterator it(directory_,ec),end;!ec&&it!=end;it.increment(ec)){
   const auto name=it->path().filename().string();
   if(name.rfind(backup_prefix,0)==0&&it->is_regular_file(ec)&&!ec){
    const bool backup_removed=std::filesystem::remove(it->path(),ec);
    if(ec)return fail(error,"cannot delete save-state recovery backup");
    removed=removed||backup_removed;
   }
   if(ec)break;
  }
  if(ec)return fail(error,"cannot inspect save-state recovery files");
  if(!removed)return fail(error,"save-state slot is empty");
  if(error)error->clear();return true;
 }
private:
 bool recover_backup(unsigned slot,std::string* error)const{
  const auto target=path_for(slot);
  const auto prefix=target.filename().string()+".bak.";
  std::error_code ec;
  if(!std::filesystem::exists(directory_,ec)||ec)
   return fail(error,"save-state slot is empty or has no recoverable backup");
  std::vector<std::filesystem::path> backups;
  for(std::filesystem::directory_iterator it(directory_,ec),end;!ec&&it!=end;it.increment(ec)){
   const auto name=it->path().filename().string();
   if(name.rfind(prefix,0)==0&&it->is_regular_file(ec)&&!ec)
    backups.push_back(it->path());
   if(ec)break;
  }
  if(ec)return fail(error,"cannot inspect save-state recovery files");
  std::sort(backups.begin(),backups.end(),[&](const auto& left,const auto& right){
   std::error_code le,re;
   const auto lt=std::filesystem::last_write_time(left,le);
   const auto rt=std::filesystem::last_write_time(right,re);
   if(!le&&!re&&lt!=rt)return lt>rt;
   return left.filename().string()>right.filename().string();
  });
  for(const auto& backup:backups){
   Snapshot candidate;std::string validation_error;
   if(!StateFile::load(backup.string(),candidate,&validation_error))continue;
   auto corrupt=target;
   corrupt += ".corrupt."+std::to_string(
       std::chrono::steady_clock::now().time_since_epoch().count());
   const bool target_exists=std::filesystem::exists(target,ec);
   if(ec)return fail(error,"cannot inspect current save-state slot");
   if(target_exists){
    std::filesystem::rename(target,corrupt,ec);
    if(ec)return fail(error,"cannot preserve damaged save-state slot for recovery");
   }
   std::filesystem::copy_file(backup,target,std::filesystem::copy_options::overwrite_existing,ec);
   if(ec){
    if(target_exists){std::error_code restore_error;std::filesystem::rename(corrupt,target,restore_error);}
    return fail(error,"cannot copy validated save-state backup");
   }
   Snapshot restored;std::string restored_error;
   if(!StateFile::load(target.string(),restored,&restored_error)){
    std::error_code cleanup_error;std::filesystem::remove(target,cleanup_error);
    if(target_exists){std::error_code restore_error;std::filesystem::rename(corrupt,target,restore_error);}
    return fail(error,"restored save-state backup failed validation");
   }
   if(error)error->clear();return true;
  }
  return fail(error,"no valid backup is available for this save-state slot");
 }
 static bool fail(std::string* error,const char* message){if(error)*error=message;return false;}
 std::filesystem::path directory_;
};
}