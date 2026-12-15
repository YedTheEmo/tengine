//==----------------- Interrupt.h - Process interruption -------------------==//
//
// Shared CLI interruption declarations.
//
//==------------------------------------------------------------------------==//

#ifndef TENGINE_LIB_CLI_INTERRUPT_H
#define TENGINE_LIB_CLI_INTERRUPT_H

namespace tengine::cli::detail {
bool interrupted();
void installInterruptHandler();
void removeInterruptHandler();
} // namespace tengine::cli::detail

#endif // TENGINE_LIB_CLI_INTERRUPT_H
