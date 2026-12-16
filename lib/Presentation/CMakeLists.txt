tengine_add_library(Presentation
  Text/Text.cpp Widgets/Widgets.cpp Menus/Menus.cpp
  Dialogue/Dialogue.cpp HUD/HUD.cpp Sprites/Sprites.cpp)
target_link_libraries(tengine_Presentation
  PUBLIC tengine::Assets tengine::Renderer tengine::Scene tengine::Platform tengine::Support)
