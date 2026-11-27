#pragma once

#include "neo/render.hpp"

#include <memory>

namespace neo::direct {

// Internal factory for the reference backend. It is deliberately kept out of
// the public common ABI; platform factories may wrap this implementation.
std::unique_ptr<IRenderBackend> make_backend();

} // namespace neo::direct
