#pragma once
namespace onix360::ui {
enum class SlotMove { Left, Right, Up, Down };
[[nodiscard]] constexpr int move_slot(int index, SlotMove move) noexcept {
 if (index < 0 || index >= 10) return 0;
 const int row = index / 5, col = index % 5;
 switch (move) {
  case SlotMove::Left: return col > 0 ? index - 1 : index;
  case SlotMove::Right: return col < 4 ? index + 1 : index;
  case SlotMove::Up: return row > 0 ? index - 5 : index;
  case SlotMove::Down: return row < 1 ? index + 5 : index;
 }
 return index;
}
}
