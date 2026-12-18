#ifndef PROCFS_H_
#define PROCFS_H_

#include <common/nodes/TargetStateStore.h>
#include <common/Common.h>
#include <app/App.h>

#include <linux/proc_fs.h>
#include <linux/seq_file.h>


void ProcFs_createGeneralDir(void);
void ProcFs_removeGeneralDir(void);
void ProcFs_createEntries(App* app);
void ProcFs_removeEntries(App* app);

int __ProcFs_open(struct inode* inode, struct file* file);

int __ProcFs_readV2_nothing(struct seq_file* file, void* p);
int __ProcFs_readV2_config(struct seq_file* file, void* p);
int __ProcFs_readV2_buildConfig(struct seq_file* file, void* p);
int __ProcFs_readV2_status(struct seq_file* file, void* p);
int __ProcFs_readV2_fsUUID(struct seq_file* file, void* p);
int __ProcFs_readV2_mgmtNodes(struct seq_file* file, void* p);
int __ProcFs_readV2_metaNodes(struct seq_file* file, void* p);
int __ProcFs_readV2_storageNodes(struct seq_file* file, void* p);
int __ProcFs_readV2_clientInfo(struct seq_file* file, void* p);
int __ProcFs_readV2_metaTargetStates(struct seq_file* file, void* p);
int __ProcFs_readV2_storageTargetStates(struct seq_file* file, void* p);
int __ProcFs_readV2_cacheStats(struct seq_file* file, void* p);

int __ProcFs_readV2_connRetriesEnabled(struct seq_file* file, void* p);
int __ProcFs_readV2_netBenchModeEnabled(struct seq_file* file, void* p);
int __ProcFs_readV2_logLevels(struct seq_file* file, void* p);

ssize_t __ProcFs_writeV2_connRetriesEnabled(struct file *file, const char __user *buf,
   size_t count, loff_t *ppos);
ssize_t __ProcFs_writeV2_netBenchModeEnabled(struct file *file, const char __user *buf,
   size_t count, loff_t *ppos);
ssize_t __ProcFs_writeV2_dropConns(struct file *file, const char __user *buf,
   size_t count, loff_t *ppos);
ssize_t __ProcFs_writeV2_logLevels(struct file *file, const char __user *buf,
   size_t count, loff_t *ppos);

int __ProcFs_read_remapConnectionFailure(struct seq_file* file, void* p);
ssize_t __ProcFs_write_remapConnectionFailure(struct file *file, const char __user *buf,
   size_t count, loff_t *ppos);

struct proc_dir_entry* __ProcFs_mkDir(const char* name, void* data);
void* __ProcFs_getProcDirEntryDataField(const struct inode* procInode);
void* __ProcFs_getProcParentDirEntryDataField(const struct inode* procInode);

#endif /* PROCFS_H_ */
