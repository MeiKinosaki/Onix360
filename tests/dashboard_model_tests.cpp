#include "onix360/ui/dashboard_model.hpp"
#include <cstdlib>
#include <iostream>
int main() {
 using namespace onix360::ui;
 if (kDashboardNavigation.size() != 6) return EXIT_FAILURE;
 if (action_for_page(DashboardPage::Library) != DashboardAction::OpenLibrary) return EXIT_FAILURE;
 if (action_for_page(DashboardPage::Content) != DashboardAction::OpenContent) return EXIT_FAILURE;
 if (action_for_page(DashboardPage::Favorites) != DashboardAction::OpenFavorites) return EXIT_FAILURE;
 if (action_for_page(DashboardPage::SaveStates) != DashboardAction::OpenSaveStates) return EXIT_FAILURE;
 if (action_for_page(DashboardPage::Video) != DashboardAction::OpenSettings) return EXIT_FAILURE;
 if (move_dashboard_selection(0, 12, 1, 0, 4) != 1) return EXIT_FAILURE;
 if (move_dashboard_selection(3, 12, 1, 0, 4) != 3) return EXIT_FAILURE;
 if (move_dashboard_selection(1, 12, 0, 1, 4) != 5) return EXIT_FAILURE;
 if (move_dashboard_selection(9, 10, 0, 1, 4) != 9) return EXIT_FAILURE;
 if (move_dashboard_selection(99, 10, 0, 0, 4) != 9) return EXIT_FAILURE;
 if (move_dashboard_selection(0, 0, 1, 1, 4) != 0) return EXIT_FAILURE;
 if (move_dashboard_selection(0, 10, 1, 0, 0) != 0) return EXIT_FAILURE;
 std::cout << "Onix360 dashboard model tests passed\n";
 return EXIT_SUCCESS;
}
