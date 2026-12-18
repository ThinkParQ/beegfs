#pragma once

#include <cstdint>

// Opaque cache-invalidation handle minted by the meta and echoed to clients.
// The 4-bit kind partition and 60-bit sub-ID layout live with the meta-side
// helpers in meta/source/components/InvalWatch.h; this common header exposes
// just the typedef and sentinel needed by shared response messages.
//
// Value 0 is reserved as "no subscription" — a response's CacheId is 0
// when the meta refused the subscription (cap hit, allocation failure, unknown watcher).
using CacheId = uint64_t;

static constexpr CacheId CACHE_ID_NONE = 0;
