# TEngine

![TEngine Logo](resources/branding/tengine-logo.png)

## Overview
A CLI-centric, non-general purpose Game Engine. It is specialized for games of roughly the following nature:
1. Hexmap-based maps (Think of Civ6)
2. Cel-Shaded Rendering (Think of Guilty Gear)
3. Tree-based, branching progression and Dialogue Options
5. Sprite3Ds (Billboards in a 3D world, inspired by DOOM Classic)

The main features I would put onto the foreground is the fact that there's a TUI editor for both hexmaps, as well as another TUI editor for writing branching stories. These are accessed through the tengine executable illustrated as follows: `./tengine map edit` and `./tengine story edit`.

### Map Editor
![Map Editor](resources/media/map-editor.gif)

### Story Editor
![Story Editor](resources/media/story-editor.gif)

### Game Code
Virtual functions are provided to be overwritten in the game code to dictate game policy.

![Game Code](resources/media/game-code.png)

## Build Instructions
Run the following in a terminal (whilst in project root):

`cmake -S . -B build -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++`

`cmake --build build --target tengine --parallel`

## Architecture
There is one canonical tool to invoke the engine's development-related commands which is the `tengine` executable. Underneath the hood, we provide a public interface through the header files found in include/. TEngine produces static libraries which will be linked directly with the game executable. The game code must override certain virtual functions provided in the header files.

Some architectural decisions worth mentioning:
1. Explicit ownership and dependency injection instead of Singletons.
2. Pimpl for implementation encapsulation.
3. Error handling through Error and Expected<T>.
4. Fixed-timestep simulation frequency (defaults to 60hz) and an uncapped rendering frequency.
5. Scoped asset ownership and explicit resource lifetimes.
6. Separation of engine mechanisms from game-specific logic (policies).

For more elaboration, refer to my TEngine articles in the following link: <[yedtheemo.github.io](https://yedtheemo.github.io/)>.

## Credit
Albeit indirectly, the following resources and projects served as great learning materials (either through code review or reading) that I just have to include them here:
1. [Game Engine Architecture](https://www.gameenginebook.com)
2. [Real Time Rendering](https://www.realtimerendering.com)
3. [Game Engine Black Book Doom](https://fabiensanglard.net/gebbdoom/)
4. [Essential Mathematics for Game Programmers](https://www.essentialmath.com/book.htm)
5. [OpenRCT2 (Source Code)](https://github.com/openrct2/openrct2)
6. [DOOM (Source Code)](https://github.com/id-software/doom)

Besides those, the coding style is drawn heavily from LLVM conventions with minor deviations.

[FTXUI](https://github.com/ArthurSonzogni/FTXUI) was used for the tooling's terminal interface.

```
⠀⠀⠀⠀⠀⣀⣠⣤⣤⣤⣤⣄⣀⠀⠀⠀⠀⠀
⠀⠀⢀⣴⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣦⡀⠀⠀
⠀⣴⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⠟⢿⣿⣷⡀⠀
⣸⣿⣿⣿⣿⣿⣿⣿⣿⣿⠟⠁⠀⣴⢿⣿⣧⠀
⣿⣿⣿⣿⣿⡿⠛⣩⠍⠀⠀⠀⠐⠉⢠⣿⣿⡇
⣿⡿⠛⠋⠉⠀⠀⠀⠀⠀⠀⠀⠀⢠⣿⣿⣿⣿
⢹⣿⣤⠄⠀⠀⠀⠀⠀⠀⠀⠀⢠⣿⣿⣿⣿⡏
⠀⠻⡏⠀⠀⠀⠀⠀⠀⠀⠀⠀⢿⣿⣿⣿⠟⠀
⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⢻⠟⠁⠀⠀
⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀

-yedhriel
```
