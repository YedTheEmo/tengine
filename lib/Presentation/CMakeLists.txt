tengine_add_library(Presentation
  Text/Text.cpp Widgets/Widgets.cpp Menus/Menus.cpp
  Dialogue/Dialogue.cpp HUD/HUD.cpp)
target_link_libraries(tengine_Presentation
  PUBLIC tengine::Assets tengine::Renderer tengine::Platform tengine::Support)
