#pragma once
#include "runtime.hpp"
#include <vector>

// Each feature lists the symbols it needs and the entries it hooks. Hook::target points at the
// variable that receives the resolved address; main.cpp dereferences it after resolving.
namespace v3mac {
// CJominiSession::IsMultiplayer() of the global session (GameIsMultiplayer, 101ce62a0). Features
// that replace game code run the native code there until two machines have been checked together.
inline bool multiplayer() { return *at<const volatile std::int32_t*>(0x106e1fee8 + 0x3e8) != 0; }
}

namespace v3mac::ship_queue {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::pace {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
void start();
}

namespace v3mac::goods {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::invest {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::migration_lookup {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::profession_cap {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::unit_number {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::diag {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}
