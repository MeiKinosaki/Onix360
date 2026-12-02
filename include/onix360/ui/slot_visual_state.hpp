#pragma once
#include "onix360/state/state_slots.hpp"
namespace onix360::ui {
enum class SlotVisualState { Empty, Valid, Recoverable, Invalid };
[[nodiscard]] inline SlotVisualState slot_visual_state(const state::StateSlots& slots, unsigned index) {
 if (!slots.exists(index))
  return slots.has_recoverable_backup(index) ? SlotVisualState::Recoverable : SlotVisualState::Empty;
 if (slots.is_valid(index)) return SlotVisualState::Valid;
 return slots.has_recoverable_backup(index) ? SlotVisualState::Recoverable : SlotVisualState::Invalid;
}
}
