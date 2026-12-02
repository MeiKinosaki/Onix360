#include "onix360/state/state_slots.hpp"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <vector>
namespace {int failures=0;void check(bool v,const char*m){if(!v){std::cerr<<"FAIL: "<<m<<'\n';++failures;}}}
int main(){
 using namespace onix360::state;
 const std::filesystem::path dir="onix360_slots_test";
 std::error_code ec;std::filesystem::remove_all(dir,ec);
 StateSlots slots(dir);std::string error;Snapshot first;first.cpu.pc=0x1111;first.ram={1,2,3};
 Snapshot second;second.cpu.pc=0x2222;second.ram={4,5,6,7};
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
 check(!has_temporary_or_backup,"successful replacement cleans temporary and backup files");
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
 std::filesystem::remove_all(dir,ec);return failures?EXIT_FAILURE:EXIT_SUCCESS;
}