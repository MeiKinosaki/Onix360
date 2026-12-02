#include "onix360/state/state_slots.hpp"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <vector>
#include <fstream>
namespace {int failures=0;void check(bool v,const char*m){if(!v){std::cerr<<"FAIL: "<<m<<'\n';++failures;}}}
int main(){
 using namespace onix360::state;
 const std::filesystem::path dir="onix360_slots_test";
 std::error_code ec;std::filesystem::remove_all(dir,ec);
 StateSlots slots(dir);std::string error;Snapshot first;first.cpu.pc=0x1111;first.ram={1,2,3};
 Snapshot second;second.cpu.pc=0x2222;second.ram={4,5,6,7};
 auto corrupt_last_byte=[](const std::filesystem::path& file){
  std::fstream stream(file,std::ios::binary|std::ios::in|std::ios::out);
  if(!stream)return false;
  stream.seekg(-1,std::ios::end);char byte=0;stream.read(&byte,1);
  if(!stream)return false;
  stream.clear();stream.seekp(-1,std::ios::end);
  byte=static_cast<char>(byte^0xFF);stream.write(&byte,1);
  return static_cast<bool>(stream);
 };
 check(!slots.exists(0),"new slot starts empty");
 check(slots.save(0,first,&error),"saves slot zero");
 check(slots.save(1,second,&error),"saves slot one");
 check(slots.exists(0)&&slots.exists(1),"lists occupied slots");
 check(slots.occupied_slots()==std::vector<unsigned>{0U,1U},
       "enumerates occupied save-state slots in numeric order");
 check(slots.available_slots().size()==8U&&slots.available_slots().front()==2U,
       "enumerates the eight available save-state slots");
 check(slots.path_for(0).extension()==".onix360",
       "uses the Onix360 save-state file extension");
 Snapshot loaded;check(slots.load(0,loaded,&error),"loads slot zero");
 check(loaded.cpu.pc==first.cpu.pc&&loaded.ram==first.ram,"slot zero restores its own snapshot");
 check(slots.load(1,loaded,&error),"loads slot one");
 check(loaded.cpu.pc==second.cpu.pc&&loaded.ram==second.ram,"slot one restores independently");
 Snapshot replacement;replacement.cpu.pc=0x3333;replacement.ram={8,9,10};
 check(slots.save(0,replacement,&error),"atomically replaces an existing slot");
 Snapshot replacement_loaded;
 check(slots.load(0,replacement_loaded,&error)&&
       replacement_loaded.cpu.pc==replacement.cpu.pc&&
       replacement_loaded.ram==replacement.ram,
       "replacement slot contains the new complete snapshot");
 bool has_temporary_or_backup=false;
 for(const auto& entry:std::filesystem::directory_iterator(dir)){
  const auto name=entry.path().filename().string();
  if(name.find(".tmp.")!=std::string::npos||name.find(".bak.")!=std::string::npos)
   has_temporary_or_backup=true;
 }
 check(!has_temporary_or_backup,"successful replacement cleans temporary files");
 auto simulated_backup=slots.path_for(0);simulated_backup += ".bak.simulated";
 std::filesystem::copy_file(slots.path_for(0),simulated_backup,
                            std::filesystem::copy_options::overwrite_existing,ec);
 check(!ec,"creates a simulated interrupted-write backup");
 {std::fstream damaged(slots.path_for(0),std::ios::binary|std::ios::in|std::ios::out);
  if(damaged){damaged.seekg(-1,std::ios::end);char byte=0;damaged.read(&byte,1);
   damaged.clear();damaged.seekp(-1,std::ios::end);byte=static_cast<char>(byte^0xFF);damaged.write(&byte,1);}}
 Snapshot recovered;
 check(slots.recover(0,&error),"recovers a validated backup after slot corruption");
 check(slots.load(0,recovered,&error)&&recovered.cpu.pc==replacement.cpu.pc&&
       recovered.ram==replacement.ram,"recovered slot contains the previous valid snapshot");
 bool preserved_corrupt_file=false;
 for(const auto& entry:std::filesystem::directory_iterator(dir))
  if(entry.path().filename().string().find("slot_0.onix360.corrupt.")==0)
   preserved_corrupt_file=true;
 check(preserved_corrupt_file,"preserves the damaged slot instead of deleting it");
 // Simulate the Windows replacement fallback: a valid backup is retained
 // beside the newly installed slot and can recover it after corruption.
 auto retained_backup=slots.path_for(0);retained_backup += ".bak.retained";
 std::filesystem::copy_file(slots.path_for(0),retained_backup,
                            std::filesystem::copy_options::overwrite_existing,ec);
 check(!ec,"creates retained backup fixture");
 check(corrupt_last_byte(slots.path_for(0)),
       "corrupts the replacement while retaining its backup");
 Snapshot retained_recovery;
 check(slots.recover(0,&error),"recovers retained backup after replacement corruption");
 check(slots.load(0,retained_recovery,&error)&&
       retained_recovery.cpu.pc==replacement.cpu.pc,
       "retained backup restores a valid prior snapshot");
 check(std::filesystem::exists(retained_backup),
       "does not discard the backup after recovery");
 check(!slots.save(StateSlots::kSlotCount,first,&error),"rejects out-of-range save slot");
 check(!slots.load(StateSlots::kSlotCount,loaded,&error),"rejects out-of-range load slot");
 check(slots.erase(0,&error)&&!slots.exists(0),"deletes selected slot");
 check(slots.exists(1),"deleting one slot preserves another");

 const auto game_a = StateSlots::for_game(dir / "per-game", "D:/Games/Alpha/default.xex");
 const auto game_b = StateSlots::for_game(dir / "per-game", "D:/Games/Beta/default.xex");
 const auto game_a_again = StateSlots::for_game(dir / "per-game", "D:/Games/Alpha/default.xex");
 check(game_a.path_for(0).parent_path() != game_b.path_for(0).parent_path(),
       "different game paths receive isolated slot directories");
 check(game_a.path_for(0).parent_path() == game_a_again.path_for(0).parent_path(),
       "the same game path resolves to a stable slot directory");
 check(game_a.save(0, first, &error), "saves slot zero for game Alpha");
 check(game_b.save(0, second, &error), "saves slot zero for game Beta");
 StateSlots reopened_a = StateSlots::for_game(dir / "per-game", "D:/Games/Alpha/default.xex");
 StateSlots reopened_b = StateSlots::for_game(dir / "per-game", "D:/Games/Beta/default.xex");
 Snapshot reopened;
 check(reopened_a.load(0, reopened, &error) && reopened.cpu.pc == first.cpu.pc,
       "Alpha slot persists independently after reopening its slot manager");
 check(reopened_b.load(0, reopened, &error) && reopened.cpu.pc == second.cpu.pc,
       "Beta slot persists independently after reopening its slot manager");
 check(reopened_a.erase(0, &error), "deletes Alpha slot after reopening its manager");
 check(!reopened_a.exists(0), "deleted Alpha slot is no longer present");
 check(reopened_b.exists(0), "deleting Alpha slot does not affect Beta slot");
 check(reopened_b.load(0, reopened, &error) && reopened.cpu.pc == second.cpu.pc,
       "Beta snapshot remains loadable after Alpha slot deletion");
 check(!reopened_a.erase(0, &error), "rejects deleting an already empty game slot");
 check(!reopened_a.erase(StateSlots::kSlotCount, &error),
       "rejects deleting an out-of-range game slot");

 // Invalid backups must never replace the current file, even if both are damaged.
 auto damaged_target=reopened_b.path_for(0);
 auto damaged_backup=damaged_target;damaged_backup += ".bak.invalid";
 std::filesystem::copy_file(damaged_target,damaged_backup,
                            std::filesystem::copy_options::overwrite_existing,ec);
 check(!ec,"creates a backup fixture for invalid-backup rejection");
 auto corrupt_last_byte=[](const std::filesystem::path& file){
  std::fstream stream(file,std::ios::binary|std::ios::in|std::ios::out);
  if(!stream)return false;
  stream.seekg(-1,std::ios::end);char byte=0;stream.read(&byte,1);
  if(!stream)return false;
  stream.clear();stream.seekp(-1,std::ios::end);
  byte=static_cast<char>(byte^0xFF);stream.write(&byte,1);
  return static_cast<bool>(stream);
 };
 check(corrupt_last_byte(damaged_target)&&corrupt_last_byte(damaged_backup),
       "corrupts both slot and backup fixtures");
 check(!reopened_b.recover(0,&error),
       "refuses to recover when every available backup is invalid");
 check(std::filesystem::exists(damaged_target)&&std::filesystem::exists(damaged_backup),
       "keeps invalid slot and backup files for manual diagnosis");
 std::filesystem::remove_all(dir,ec);return failures?EXIT_FAILURE:EXIT_SUCCESS;
}