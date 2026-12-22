#pragma once

#include <common/sem.h>
#include <fs/file.h>
#include <fs/inode.h>

File *fd2file(int fd);
int copy_path(const char *path, char *buffer, usize size);
Inode *at_base(int dirfd, const char *path);
int validate_at_dirfd(int dirfd, const char *path);
int truncate_open_inode(Inode *ip, usize size);
int fdalloc(File *f);

extern SleepLock fs_namespace_lock;
