#pragma once

#include <common/net/message/NetMessage.h>
#include <common/storage/EntryInfo.h>
#include <cstdint>
#include "InvalWatch.h"

// Helpers to mint CacheIds for the watcher associated with this response's socket.
// A NULL commContext means the handshake was refused (or the client didn't
// handshake), so no watcher is registered — return CACHE_ID_NONE and let
// the RPC proceed without a subscription.
//
// outVersion (optional): receives the entry's current version, to be sent to
// the client alongside the data. See mint_inode_cacheid() / mint_dentry_cacheid().

// Mint the CacheId identifying this inode and report its version, for
// embedding in the RPC's response. Does NOT register a watch — the client
// subscribes explicitly over its subscription channel once it decides to
// cache. Returns CACHE_ID_NONE if no watcher is registered on this socket.
// With watch, this watcher's watch is armed at that version (see mint_inode_cacheid()).
static inline CacheId mint_inode_cacheid_for_connected_watcher(NetMessage::ResponseContext& ctx, EntryInfo *entryInfo, uint64_t *outVersion = nullptr, bool watch = false)
{
   Watcher *watcher = (Watcher *) ctx.getSocket()->commContext;
   if (! watcher)
      return CACHE_ID_NONE;
   InodeId key;
   if (! read_inodeid(entryInfo->getEntryID(), &key))
      return CACHE_ID_NONE;
   return mint_inode_cacheid(key, outVersion, watch ? watcher : NULL);
}

// Mint the CacheId for the (parent, name) binding. Called by LookupIntent on
// both the SUCCESS and PATHNOTEXISTS paths. Returns CACHE_ID_NONE on missing
// watcher or malformed parent EntryID. Registers no watch; see above.
static inline CacheId mint_dentry_cacheid_for_connected_watcher(NetMessage::ResponseContext& ctx,
   std::string const& parentEntryID, std::string const& name, uint64_t *outVersion = nullptr)
{
   Watcher *watcher = (Watcher *) ctx.getSocket()->commContext;
   if (! watcher)
      return CACHE_ID_NONE;
   InodeId parentKey;
   if (! read_inodeid(parentEntryID, &parentKey))
      return CACHE_ID_NONE;
   return mint_dentry_cacheid(parentKey, name, outVersion);
}
