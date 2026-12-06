#include "onix360/ui/slot_navigation.hpp"
#include <cstdlib>
#include <iostream>
int main() {
 using onix360::ui::SlotMove;
 using onix360::ui::move_slot;
 for (int i=0;i<10;++i) {
  if (move_slot(i,SlotMove::Left)!=(i%5==0?i:i-1)) return EXIT_FAILURE;
  if (move_slot(i,SlotMove::Right)!=(i%5==4?i:i+1)) return EXIT_FAILURE;
  if (move_slot(i,SlotMove::Up)!=(i<5?i:i-5)) return EXIT_FAILURE;
  if (move_slot(i,SlotMove::Down)!=(i>=5?i:i+5)) return EXIT_FAILURE;
 }
 if (move_slot(-1,SlotMove::Right)!=0 || move_slot(10,SlotMove::Left)!=0) return EXIT_FAILURE;
 std::cout << "Onix360 slot navigation tests passed\n";
 return EXIT_SUCCESS;
}
