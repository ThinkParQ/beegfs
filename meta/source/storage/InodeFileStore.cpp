#include <common/threading/UniqueRWLock.h>
#include <common/threading/RWLockGuard.h>
#include <program/Program.h>
#include <components/InvalWatch.h>
#include "InodeFileStore.h"


/**
 * check if the given ID is in the store
 *
 */
bool InodeFileStore::isInStore(const std::string& fileID)
{
   RWLockGuard lock(rwlock, SafeRWLock_READ);

   return inodes.count(fileID) > 0;
}

/**
 * Get the referencer and delete this ID from the map. Mainly used to move the referencer between
 * Stores.
 */
FileInodeReferencer* InodeFileStore::getReferencerAndDeleteFromMap(const std::string& fileID)
{
   RWLockGuard lock(rwlock, SafeRWLock_WRITE);

   InodeMapIter iter = this->inodes.find(fileID);

   if(iter != inodes.end() )
   { // exists in map
      auto fileRefer = iter->second;
      this->inodes.erase(iter);
      return fileRefer;
   }

   return nullptr;

}

/**
 * References a file to be known to already referenced.
 * Also could be called "referenceReferencedFile"
 *
 * Note: remember to call releaseFileInode()
 *
 * Note: a shared lock is sufficient here because FileInodeReferencer counts references
 * atomically and entries are only ever erased under the exclusive lock.
 *
 * @return NULL if no such file exists
 */
FileInode* InodeFileStore::referenceLoadedFile(const std::string& entryID)
{
   RWLockGuard lock(rwlock, SafeRWLock_READ);

   InodeMapIter iter = this->inodes.find(entryID);

   if(iter != this->inodes.end() )
      return referenceFileInodeMapIterUnlocked(iter);

   return nullptr;
}


/**
 * Note: remember to call releaseFileInode()
 *
 * Note: only the load-and-insert case modifies the map, so the lookup is done under a shared
 * lock first and the exclusive lock is taken only when an inode actually has to be loaded.
 *
 * @param loadFromDisk - true for the per-directory InodeFileStore, false for references
 *                       from MetaStore (global map)
 * @param checkLockStore - true in most cases, triggers check if file is locked due
 *                         to internal meta operations
 * @return A pair of FileInode* and FhgfsOpsErr. FileInode* NULL if no such file exists.
 */
FileInodeRes InodeFileStore::referenceFileInode(EntryInfo* entryInfo, bool loadFromDisk, bool checkLockStore)
{
   {  /* a hit only bumps an atomic refcount, and a miss with nothing to load modifies
        nothing, so a shared lock is sufficient for both cases. */
      RWLockGuard lock(rwlock, SafeRWLock_READ);

      InodeMapIter iter = this->inodes.find(entryInfo->getEntryID() );
      if (iter != this->inodes.end() )
      {
         FileInode* inode = referenceFileInodeMapIterUnlocked(iter);
         return {inode, inode ? FhgfsOpsErr_SUCCESS : FhgfsOpsErr_PATHNOTEXISTS};
      }

      if (!loadFromDisk)
         return {nullptr, FhgfsOpsErr_PATHNOTEXISTS};
   }

   // we have to load and insert => exclusive; the unlocked helper re-does the lookup
   RWLockGuard lock(rwlock, SafeRWLock_WRITE);
   return referenceFileInodeUnlocked(entryInfo, loadFromDisk, checkLockStore);
}

/**
 * Note: this->rwlock needs to be write locked
 *
 * @param entryInfo        entry information of the file.
 * @param loadFromDisk     If true, load inode from disk if not already in memory.
 * @param checkLockStore   If true, verify that the inode is not locked by internal meta operations.
 *
 * @return  A pair of FileInode* and the FhgfsOpsErr. FileInode* will be set to nullptr on failure.
 */
FileInodeRes InodeFileStore::referenceFileInodeUnlocked(EntryInfo* entryInfo, bool loadFromDisk, bool checkLockStore)
{
   FileInode* inode = nullptr;
   FhgfsOpsErr retVal = FhgfsOpsErr_PATHNOTEXISTS;

   InodeMapIter iter =  this->inodes.find(entryInfo->getEntryID() );
   if (iter == this->inodes.end() && loadFromDisk)
   {  // inode not in store => attempt to load it
      if (likely(checkLockStore))
      {
         // checkLockStore=true: ensure inode isn't locked by internal operations
         // (e.g., chunk balancing, access flag updates, HSM state transitions)
         MetaStore* metaStore = Program::getApp()->getMetaStore();
         GlobalInodeLockStore* inodeLockStore = metaStore->getInodeLockStore();
         if (!inodeLockStore->lookupFileInode(entryInfo))
         {  // inode is not locked => try to load it
            loadAndInsertFileInodeUnlocked(entryInfo, iter);
         }
         else
         {  // inode is locked => return error to caller
            return {nullptr, FhgfsOpsErr_INODELOCKED};
         }
      }
      else
      {
         // checkLockStore=false: skip lock check (used by internal meta operations)
         loadAndInsertFileInodeUnlocked(entryInfo, iter);
      }
   }

   if (iter != this->inodes.end())
   {  // inode exists in store
      inode = referenceFileInodeMapIterUnlocked(iter);
      if (inode)
      {
         retVal = FhgfsOpsErr_SUCCESS;
      }
   }

   return {inode, retVal};
}

/**
 * Return an unreferenced inode object. The inode is also not exclusively locked.
 */
FhgfsOpsErr InodeFileStore::getUnreferencedInodeUnlocked(EntryInfo* entryInfo, FileInode*& outInode)
{
   FileInode* inode = NULL;
   FhgfsOpsErr retVal = FhgfsOpsErr_PATHNOTEXISTS;

   InodeMapIter iter =  this->inodes.find(entryInfo->getEntryID() );

   if(iter == this->inodes.end() )
   { // not in map yet => try to load it.
      loadAndInsertFileInodeUnlocked(entryInfo, iter);
   }

   if(iter != this->inodes.end() )
   { // outInode exists => check whether no references etc. exist
      FileInodeReferencer* inodeRefer = iter->second;
      inode = inodeRefer->getReferencedObject();

      if(inodeRefer->getRefCount() ||
        (inode->getExclusiveThreadID() && inode->getExclusiveThreadID() != System::getPosixTID() ) )
      {
         retVal = FhgfsOpsErr_INUSE;
         inode = NULL;

         /* note: We do not unload the outInode here (if we loaded it in this method),
          *       because freshly loaded inodes can't be referenced or exclusive and hence
          *       they cannot be "in use".  */
      }
      else
         retVal = FhgfsOpsErr_SUCCESS;
   }

   if (inode && !inode->getIsInlined())
   {
      // At this point, we hold an exclusive lock on an unreferenced inode. Historically, this
      // lock was required to prevent concurrent operations (like open or lookup) from accessing
      // the inode while a rename was in progress — ensuring the inode state remained stable until
      // the operation completed.
      // However, this locking requirement only applies to inlined inodes, which are tightly
      // coupled with their dentries and directly affected by dentry-level changes. In contrast,
      // non-inlined inodes — which gets de-inlined when the first hardlink is created — are stored
      // independently from dentries on the disk. Even if the file now has only one remaining link,
      // it may still be non-inlined due to prior hardlinks.
      // Since rename operations only modify the dentry and not the inode itself, and because this
      // inode is non-inlined and already isolated from dentry coupling, we no longer need to retain
      // the exclusive lock. Instead, we simply trigger cleanup for this unreferenced inode.
      deleteUnreferencedInodeUnlocked(entryInfo->getEntryID() );
      inode = NULL;
      retVal = FhgfsOpsErr_INUSE;
   }

   outInode = inode;
   return retVal;
}

/**
 * referece an a file from InodeMapIter
 * NOTE: iter should have been checked by the caller: iter != this->inodes.end()
 *
 * Locking: callers may hold this->rwlock either shared or exclusive. Taking the reference
 * under a shared lock is safe because the refcount is atomic and entries are only erased
 * under the exclusive lock.
 */
FileInode* InodeFileStore::referenceFileInodeMapIterUnlocked(InodeMapIter& iter)
{
   if (unlikely(iter == inodes.end() ) )
      return nullptr;

   FileInodeReferencer* inodeRefer = iter->second;
   FileInode* inodeNonRef = inodeRefer->getReferencedObject();

   if(!inodeNonRef->getExclusiveThreadID() ||
      inodeNonRef->getExclusiveThreadID() == System::getPosixTID() )
   {
      FileInode* inode = inodeRefer->reference();
      // note: we don't need to check unload here, because exclusive means there already is a
      // reference so we definitely didn't load here

      LOG_DBG(GENERAL, SPAM, "Reference file inode.", ("FileInodeID", iter->first),
            ("Refcount", inodeRefer->getRefCount()));
      return inode;
   }

   return nullptr;
}

/**
 * Decrease the inode reference counter using the given iter.
 *
 * Note: InodeFileStore needs to be write-locked.
 *
 * @return number of inode references after release()
 */
unsigned InodeFileStore::decreaseInodeRefCountUnlocked(InodeMapIter& iter)
{
   // decrease refount
   FileInodeReferencer* inodeRefer = iter->second;

   unsigned refCount = (unsigned) inodeRefer->release();

   LOG_DBG(GENERAL, SPAM, "Release file inode.", ("FileInodeID", iter->first),
         ("Refcount", inodeRefer->getRefCount()));

   if(!refCount)
   { // dropped last reference => unload outInode
      delete(inodeRefer);
      this->inodes.erase(iter);
   }


   return refCount;
}

/**
 * Close the given file. Also updates the InodeFile on disk.
 */
bool InodeFileStore::closeFile(EntryInfo* entryInfo, FileInode* inode, unsigned accessFlags,
   unsigned* outNumHardlinks, unsigned* outNumRefs, bool& outLastWriterClosed)
{
   const bool wasReadOnly = (accessFlags & OPENFILE_ACCESS_MASK_RW) == OPENFILE_ACCESS_READ;
   RWLockGuard lock(rwlock, SafeRWLock_WRITE);

   *outNumHardlinks = 1; // (we're careful here about inodes that are not currently open)
   outLastWriterClosed = false;

   InodeMapIter iter = this->inodes.find(inode->getEntryID() );
   if (iter != this->inodes.end() )
   { // outInode exists

      *outNumHardlinks = inode->getNumHardlinks();

      // Store inode information on disk, they have been set with inode->setDynAttribs() before
      entryInfo->setInodeInlinedFlag(inode->getIsInlined() );
      inode->decNumSessionsAndStore(entryInfo, accessFlags);

      // Here, we monitor the final closure of files opened for writing, including append mode.
      // To identify when the last writer closes the file, we consider the following conditions:
      // 1. Whether the file was originally opened with write, append, or read-write permissions.
      // 2. Whether the count of write sessions associated with the file has dropped to zero.
      if (!(accessFlags & OPENFILE_ACCESS_READ) && !inode->getNumSessionsWrite())
         outLastWriterClosed = true;

      *outNumRefs = decreaseInodeRefCountUnlocked(iter);

      
      // Skip InvalWatch trigger for read-only closes. Read-only access does not
      // change inode data or attributes; other watchers have nothing to invalidate.
      if (!wasReadOnly)
      {
         // Trigger InvalWatch invalidation event
         invalidate_target_by_entryid(entryInfo->getEntryID());
      }

      return true;
   }

   return false;
}

/**
 * @param outNumHardlinks for quick on-close unlink check (may not be NULL!)
 * @return false if file was not in store at all, true if we found the file in the store
 */
bool InodeFileStore::releaseFileInode(FileInode* inode)
{
   RWLockGuard lock(rwlock, SafeRWLock_WRITE);

   InodeMapIter iter = this->inodes.find(inode->getEntryID() );
   if(iter != this->inodes.end() )
   { // outInode exists => decrease refCount
      decreaseInodeRefCountUnlocked(iter);
      return true;
   }

   return false;
}

/**
 * Check whether the file is unlinkable (not in use).
 * Can either be used with a reference or a fileID.
 *
 * @return FhgfsOpsErr_SUCCESS when not in use, FhgfsOpsErr_INUSE when the inode is referenced and
 *    FhgfsOpsErr_PATHNOTEXISTS when it is exclusively locked.
 */
FhgfsOpsErr InodeFileStore::isUnlinkableUnlocked(EntryInfo* entryInfo)
{
   std::string entryID = entryInfo->getEntryID();

   InodeMapCIter iter = inodes.find(entryID);
   if(iter != inodes.end() )
   {
      FileInodeReferencer* fileRefer = iter->second;
      FileInode* inode = fileRefer->getReferencedObject();

      if(fileRefer->getRefCount() )
         return FhgfsOpsErr_INUSE;
      else
      if(inode->getExclusiveThreadID() && inode->getExclusiveThreadID() != System::getPosixTID() )
         return FhgfsOpsErr_PATHNOTEXISTS; /* TODO: Not correct (if rename() fails), but will be
                                              *       FIXED using the per-file checkMap holds. */
   }

   return FhgfsOpsErr_SUCCESS;
}

FhgfsOpsErr InodeFileStore::isUnlinkable(EntryInfo* entryInfo)
{
   RWLockGuard lock(rwlock, SafeRWLock_READ);

   return this->isUnlinkableUnlocked(entryInfo);
}

/**
 * @param outInode will be set to the unlinked file and the object must then be deleted by the
 * caller (can be NULL if the caller is not interested in the file)
 */
FhgfsOpsErr InodeFileStore::unlinkFileInodeUnlocked(EntryInfo* entryInfo,
      std::unique_ptr<FileInode>* outInode)
{
   if(outInode)
      outInode->reset();

   std::string entryID = entryInfo->getEntryID();

   FhgfsOpsErr unlinkableRes = isUnlinkableUnlocked(entryInfo);
   if(unlinkableRes != FhgfsOpsErr_SUCCESS)
      return unlinkableRes;

   if (outInode)
   {
      outInode->reset(createUnreferencedInodeUnlocked(entryInfo));
      if (!*outInode)
         return FhgfsOpsErr_PATHNOTEXISTS;
   }

   bool unlinkRes = FileInode::unlinkStoredInodeUnlocked(entryID, entryInfo->getIsBuddyMirrored());
   if(!unlinkRes)
   {
      if(outInode)
         outInode->reset();

      return FhgfsOpsErr_INTERNAL;
   }

   //Trigger InvalWatch invalidation event
   if (! invalidate_target_by_entryid(entryInfo->getEntryID()))
   {
      // trigger failed. What to do?
   }
   return FhgfsOpsErr_SUCCESS;
}

/**
 * @param outFile will be set to the unlinked file and the object must then be deleted by the caller
 * (can be NULL if the caller is not interested in the file)
 */
FhgfsOpsErr InodeFileStore::unlinkFileInode(EntryInfo* entryInfo,
      std::unique_ptr<FileInode>* outInode)
{
   RWLockGuard lock(rwlock, SafeRWLock_WRITE);

   return unlinkFileInodeUnlocked(entryInfo, outInode);
}

/**
 * Note: This works by serializing the original and marking the object unreferencable (exclusive),
 * so remember to call movingCancel() or movingComplete()
 *
 * @param buf target buffer for serialization (only valid if success is returned)
 * @param bufLen must be at least META_SERBUF_SIZE
 * @param outUsedBufLen the used bufLen
 */
FhgfsOpsErr InodeFileStore::moveRemoteBegin(EntryInfo* entryInfo, char* buf, size_t bufLen,
   size_t* outUsedBufLen)
{
   const char* logContext = "Serialize Inode";

   if(bufLen < META_SERBUF_SIZE)
   {
      LogContext(logContext).log(Log_ERR, "Error: Buffer too small!");
      return FhgfsOpsErr_INTERNAL;
   }

   RWLockGuard lock(rwlock, SafeRWLock_WRITE);

   FileInode* inode;
   FhgfsOpsErr retVal = getUnreferencedInodeUnlocked(entryInfo, inode); // does not set refCount
   if (retVal == FhgfsOpsErr_SUCCESS)
   {
      /* We got an inode, which is in the map, but is unreferenced. Now we are going to exclusively
       * lock it. If another thread should try to reference it, it will fail due to this lock.
       */
      inode->setExclusiveTID(System::getPosixTID() );

      /* Set the origParentEntryID before serializing and moving the inode / file. It is not set
       * by default to avoid additional diskData for most files.
       */
      inode->setPersistentOrigParentID(entryInfo->getParentEntryID() );

      Serializer ser(buf, bufLen);
      inode->serializeMetaData(ser);

      // Serialize RST info (if present)
      if (inode->getIsRstAvailable())
         ser % inode->rstInfo;

      *outUsedBufLen = ser.size();

      //Trigger InvalWatch invalidation event
      if (! invalidate_target_by_entryid(entryInfo->getEntryID()))
      {
         // trigger failed. What to do?
      }
   }

   return retVal;
}


/**
 * Finish the rename/move operation by deleting the inode object.
 */
FhgfsOpsErr InodeFileStore::moveRemoteComplete(const std::string& entryID)
{
   // moving succeeded => delete original
   RWLockGuard lock(rwlock, SafeRWLock_WRITE);
   return deleteUnreferencedInodeUnlocked(entryID);
}

/**
 * Finish the rename/move operation by deleting the inode object.
 *
 * @param entryID The ID of the inode to delete
 * @return FhgfsOpsErr_SUCCESS if inode is deleted successfully,
 *         FhgfsOpsErr_INUSE if inode is referenced by concurrent operations,
 *         FhgfsOpsErr_PATHNOTEXISTS if inode not found in this store
 */
FhgfsOpsErr InodeFileStore::deleteUnreferencedInodeUnlocked(const std::string& entryID)
{
   InodeMapIter iter = inodes.find(entryID);
   if (iter != inodes.end() )
   {  // inode exists
      FileInodeReferencer* fileRefer = iter->second;

      // CRITICAL: Check for active inode references before deletion.
      //
      // This prevents a race condition involving rename(), hardlink(), and open():
      // 1. Just before moveRemoteFileBegin(), a concurrent hardlink() operation makes
      //    the inode non-inlined.
      // 2. Since EntryInfo::getIsInlined() still returns true, we incorrectly load an
      //    "unreferenced" inode into the parent directory's file store and acquire
      //    an exclusive lock on it.
      // 3. A concurrent open() operation references the inode in the global store
      //    (since non-inlined inodes are always accessed there), setting refCount to 1.
      // 4. moveRemoteComplete() calls this function to delete the inode from
      //    the global store (which is always checked first), even though the "unreferenced"
      //    inode is still present in the parent directory's file store.
      // 5. Without this check, we would delete an actively used inode, causing use-after-free
      //    errors during the subsequent close() operation, leading to a crash.
      if (fileRefer->getRefCount())
      {
         LOG(GENERAL, WARNING, "Tried to delete unreferenced inode, but it is referenced.",
            ("EntryID", entryID), ("RefCount", fileRefer->getRefCount() ) );
         return FhgfsOpsErr_INUSE; // cannot free inode object, because it is referenced
      }

      delete fileRefer;
      inodes.erase(entryID);
      return FhgfsOpsErr_SUCCESS;
   }
   return FhgfsOpsErr_PATHNOTEXISTS;
}

/**
 * Note: This does not load any entries, so it will only return the number of already loaded
 * entries. (Only useful for debugging and statistics probably.)
 */
size_t InodeFileStore::getSize()
{
   RWLockGuard lock(rwlock, SafeRWLock_READ);

   return inodes.size();
}

/**
 * Opens a file and increments the session count if the file is in an accessible state.
 *
 * This function references the file inode, checks if the file's state allows the requested
 * access type, and increments the appropriate session counter if access is permitted.
 * If the file is in a locked state, the function returns an error.
 *
 * Note: Open inodes are always also implicitly referenced.
 *
 * @param entryInfo    entry info of the file to be opened
 * @param accessFlags  OPENFILE_ACCESS_... flags
 * @param outInode     Output parameter that will hold the referenced inode on success
 * @param loadFromDisk - true for access from DirInode, false for access from MetaStore
 */
FhgfsOpsErr InodeFileStore::openFile(EntryInfo* entryInfo, unsigned accessFlags,
   FileInode*& outInode, bool loadFromDisk, bool bypassAccessCheck)
{
   FhgfsOpsErr referenceRes;
   FileInodeRes FileInodeResPair = referenceFileInode(entryInfo, loadFromDisk, true);
   outInode = FileInodeResPair.first;
   referenceRes = FileInodeResPair.second;

   if (!outInode)
      return referenceRes;

   FhgfsOpsErr openRes = outInode->checkAccessAndOpen(accessFlags, bypassAccessCheck);
   if (openRes != FhgfsOpsErr_SUCCESS)
   {
      releaseFileInode(outInode);
      outInode = nullptr;
      return openRes;
   }

   return referenceRes;
}

/**
 * get the statData of an inode
 *
 * @param loadFromDisk   if false and the inode is not referenced yet
 *                       we are not going to try to get data from disk.
 */
FhgfsOpsErr InodeFileStore::stat(EntryInfo* entryInfo, bool loadFromDisk, StatData& outStatData)
{
   std::string entryID = entryInfo->getEntryID();

   UniqueRWLock lock(rwlock, SafeRWLock_READ);

   InodeMapIter iter = inodes.find(entryID);
   if(iter != inodes.end() )
   { // inode loaded
      FileInodeReferencer* fileRefer = iter->second;
      FileInode* inode = fileRefer->getReferencedObject();

      return inode->getStatData(outStatData);
   }

   lock.unlock(); // no need to keep the lock anymore

   if (loadFromDisk)
   {  // not loaded => static stat
      return FileInode::getStatData(entryInfo, outStatData);
   }

   return FhgfsOpsErr_PATHNOTEXISTS;
}

/**
 * @param validAttribs SETATTR_CHANGE_...-Flags.
 */
FhgfsOpsErr InodeFileStore::setAttr(EntryInfo* entryInfo, int validAttribs,
   SettableFileAttribs* attribs)
{
   FhgfsOpsErr result = FhgfsOpsErr_PATHNOTEXISTS;

   std::string entryID = entryInfo->getEntryID();

   RWLockGuard lock(rwlock, SafeRWLock_WRITE);

   InodeMapIter iter = inodes.find(entryID);
   if(iter == inodes.end() )
   { // not loaded => load, apply, destroy

      // Note: A very uncommon code path, as SetAttrMsgEx::setAttr() references the inode first.

      std::unique_ptr<FileInode> inode(FileInode::createFromEntryInfo(entryInfo));

      if(inode)
      { // loaded
         bool setRes = inode->setAttrData(entryInfo, validAttribs, attribs);

         if(likely(setRes) )
         { // attr update succeeded
            result = FhgfsOpsErr_SUCCESS;
         }
         else
            result = FhgfsOpsErr_INTERNAL;
      }
   }
   else
   { // inode loaded
      FileInodeReferencer* inodeRefer = iter->second;
      FileInode* inode = inodeRefer->getReferencedObject();

      if(!inode->getExclusiveThreadID() || inode->getExclusiveThreadID() == System::getPosixTID() )
      {
         bool setRes = inode->setAttrData(entryInfo, validAttribs, attribs);

         if(likely(setRes) )
         { // attr update succeeded
            result = FhgfsOpsErr_SUCCESS;
         }
         else
            result = FhgfsOpsErr_INTERNAL;
      }
   }

   if (result == FhgfsOpsErr_SUCCESS)
   {
      // Maybe no a great idea to use this helper instead of
      // invalidate_target() directly.
      // The helper incurs some more latency for looking up by entryId.
      if (! invalidate_target_by_entryid(entryInfo->getEntryID()))
      {
         // trigger failed. What to do?
      }
   }

   return result;
}

/**
 * Loads a file and inserts it into the map.
 *
 * Note: Caller must make sure that the element wasn't in the map before.
 *
 * @return newElemIter only valid if true is returned, untouched otherwise
 */
bool InodeFileStore::loadAndInsertFileInodeUnlocked(EntryInfo* entryInfo, InodeMapIter& newElemIter)
{
   FileInode* inode = FileInode::createFromEntryInfo(entryInfo);
   if(!inode)
      return false;

   std::string entryID = entryInfo->getEntryID();
   newElemIter = inodes.insert(InodeMapVal(entryID, new FileInodeReferencer(inode) ) ).first;

   return true;
}

/**
 * Insert the existing FileInodeReferencer into the map.
 *
 * This is mainly required to move references between stores (per-directory to metaStore)
 */
bool InodeFileStore::insertReferencer(std::string entryID, FileInodeReferencer* fileRefer)
{
   RWLockGuard lock(rwlock, SafeRWLock_WRITE);

   return this->inodes.insert(InodeMapVal(entryID, fileRefer) ).second;
}


void InodeFileStore::clearStoreUnlocked()
{
   App* app = Program::getApp();

   LOG_DBG(GENERAL, DEBUG, "InodeFileStore::clearStoreUnlocked",
         ("# of loaded entries to be cleared", inodes.size()));

   for(InodeMapIter iter = inodes.begin(); iter != inodes.end(); iter++)
   {
      FileInode* file = iter->second->getReferencedObject();

      if(unlikely(file->getNumSessionsAll() ) )
      { // check whether file was still open
         LOG_DBG(GENERAL, DEBUG, "File was still open during shutdown.", file->getEntryID(),
               file->getNumSessionsAll());

         if (!app->getSelfTerminate() )
            LogContext(__func__).logBacktrace();
      }

      delete(iter->second);
   }

   inodes.clear();
}

/**
 * Increase or decrease the link count of an inode by the given value
 */
FhgfsOpsErr InodeFileStore::incDecLinkCount(FileInode& inode, EntryInfo* entryInfo, int value)
{
   std::string entryID = entryInfo->getEntryID();

   bool setRes = inode.incDecNumHardLinks(entryInfo, value);
   if(likely(setRes) )
   {  //  update succeeded
      return FhgfsOpsErr_SUCCESS;
   }
   else
      return FhgfsOpsErr_INTERNAL;
}

