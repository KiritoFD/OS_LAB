#include <fcntl.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <stddef.h>

#include "syscall.h"
#include "sysfile.h"
#include <common/defines.h>
#include <common/string.h>
#include <fs/block_device.h>
#include <fs/file.h>
#include <fs/fs.h>
#include <fs/inode.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <kernel/proc.h>
#include <kernel/sched.h>

static bool bonus_dir_empty(Inode *dir)
{
    DirEntry entry;
    for (usize off = 2 * sizeof(entry); off < dir->entry.num_bytes;
         off += sizeof(entry)) {
        if (inodes.read(dir, (u8 *)&entry, off, sizeof(entry)) != sizeof(entry))
            return false;
        if (entry.inode_no != 0)
            return false;
    }
    return true;
}

struct linux_dirent64 {
    u64 ino;
    i64 off;
    u16 reclen;
    u8 type;
    char name[];
} __attribute__((packed));

#define LINUX_DT_CHR 2
#define LINUX_DT_DIR 4
#define LINUX_DT_REG 8

define_syscall(getdents64, int fd, void *buffer, usize size)
{
    File *f = fd2file(fd);
    if (f == NULL)
        return -EBADF;
    if (size > LONG_MAX)
        return -EINVAL;
    if (size == 0)
        return -EINVAL;
    if (!user_writeable(buffer, size))
        return -EFAULT;
    if (f->type != FD_INODE)
        return -ENOTDIR;

    unalertable_acquire_sleeplock(&fs_namespace_lock);
    acquire_sleeplock(&f->lock);
    Inode *ip = f->ip;
    inodes.lock(ip);
    if (ip->entry.type != INODE_DIRECTORY) {
        inodes.unlock(ip);
        release_sleeplock(&f->lock);
        release_sleeplock(&fs_namespace_lock);
        return -ENOTDIR;
    }
    if (ip->entry.num_links == 0) {
        inodes.unlock(ip);
        release_sleeplock(&f->lock);
        release_sleeplock(&fs_namespace_lock);
        return -ENOENT;
    }
    if (f->off % sizeof(DirEntry) != 0) {
        inodes.unlock(ip);
        release_sleeplock(&f->lock);
        release_sleeplock(&fs_namespace_lock);
        return -EINVAL;
    }

    usize cursor = f->off;
    usize written = 0;
    usize returned_cursor = cursor;
    while (cursor + sizeof(DirEntry) <= ip->entry.num_bytes) {
        DirEntry entry;
        if (inodes.read(ip, (u8 *)&entry, cursor, sizeof(entry)) != sizeof(entry)) {
            inodes.unlock(ip);
            release_sleeplock(&f->lock);
            release_sleeplock(&fs_namespace_lock);
            return written != 0 ? (i64)written : -EIO;
        }
        if (block_device_failed()) {
            inodes.unlock(ip);
            release_sleeplock(&f->lock);
            release_sleeplock(&fs_namespace_lock);
            return written != 0 ? (i64)written : -EIO;
        }
        usize next = cursor + sizeof(entry);
        if (entry.inode_no == 0) {
            cursor = next;
            continue;
        }
        usize name_len = 0;
        while (name_len < sizeof(entry.name) && entry.name[name_len] != 0)
            name_len++;
        if (name_len == sizeof(entry.name)) {
            inodes.unlock(ip);
            release_sleeplock(&f->lock);
            release_sleeplock(&fs_namespace_lock);
            return written != 0 ? (i64)written : -EIO;
        }
        usize reclen = (19 + name_len + 1 + 7) & ~(usize)7;
        if (reclen > size - written) {
            if (written == 0) {
                inodes.unlock(ip);
                release_sleeplock(&f->lock);
                release_sleeplock(&fs_namespace_lock);
                return -EINVAL;
            }
            break;
        }
        u8 record[40] = {0};
        struct linux_dirent64 *de = (struct linux_dirent64 *)record;
        de->ino = entry.inode_no;
        de->off = next;
        de->reclen = (u16)reclen;
        if (strncmp(entry.name, ".", sizeof(entry.name)) == 0 ||
            strncmp(entry.name, "..", sizeof(entry.name)) == 0) {
            de->type = LINUX_DT_DIR;
        } else {
            Inode *child = inodes.get(entry.inode_no);
            if (child == NULL) {
                inodes.unlock(ip);
                release_sleeplock(&f->lock);
                release_sleeplock(&fs_namespace_lock);
                return written ? (i64)written : -ENOMEM;
            }
            inodes.lock(child);
            switch (child->entry.type) {
            case INODE_DIRECTORY: de->type = LINUX_DT_DIR; break;
            case INODE_REGULAR: de->type = LINUX_DT_REG; break;
            case INODE_DEVICE: de->type = LINUX_DT_CHR; break;
            default: de->type = 0; break;
            }
            inodes.unlock(child);
            inodes.put(NULL, child);
        }
        memcpy(de->name, entry.name, name_len);
        if (copyout_prepared(&thisproc()->pgdir, (u8 *)buffer + written,
                             record, reclen) != 0) {
            inodes.unlock(ip);
            release_sleeplock(&f->lock);
            release_sleeplock(&fs_namespace_lock);
            return written != 0 ? (i64)written : -EFAULT;
        }
        cursor = next;
        returned_cursor = next;
        written += reclen;
    }
    f->off = written ? returned_cursor : cursor;
    inodes.unlock(ip);
    release_sleeplock(&f->lock);
    release_sleeplock(&fs_namespace_lock);
    return written;
}

define_syscall(pread64, int fd, char *buffer, usize size, u64 offset)
{
    File *f = fd2file(fd);
    if (f == NULL)
        return -EBADF;
    if (f->type != FD_INODE)
        return -ESPIPE;
    inodes.lock(f->ip);
    InodeType type = f->ip->entry.type;
    inodes.unlock(f->ip);
    if (type == INODE_DIRECTORY)
        return -EISDIR;
    if (type != INODE_REGULAR)
        return -ESPIPE;
    if (!f->readable)
        return -EBADF;
    if ((i64)offset < 0 || size > LONG_MAX)
        return -EINVAL;
    if (size == 0)
        return file_pread(f, buffer, 0, offset);
    if (!user_writeable(buffer, size))
        return -EFAULT;
    return file_pread(f, buffer, (isize)size, offset);
}

define_syscall(pwrite64, int fd, const char *buffer, usize size, u64 offset)
{
    File *f = fd2file(fd);
    if (f == NULL)
        return -EBADF;
    if (f->type != FD_INODE)
        return -ESPIPE;
    inodes.lock(f->ip);
    InodeType type = f->ip->entry.type;
    inodes.unlock(f->ip);
    if (type == INODE_DIRECTORY)
        return -EISDIR;
    if (type != INODE_REGULAR)
        return -ESPIPE;
    if (!f->writable)
        return -EBADF;
    if ((i64)offset < 0 || size > LONG_MAX)
        return -EINVAL;
    if (size == 0)
        return file_pwrite(f, (char *)buffer, 0, offset);
    if (!user_readable(buffer, size))
        return -EFAULT;
    return file_pwrite(f, (char *)buffer, (isize)size, offset);
}

static int sync_fd(int fd)
{
    File *f = fd2file(fd);
    if (f == NULL)
        return -EBADF;
    if (f->type != FD_INODE)
        return -EINVAL;
    inodes.lock(f->ip);
    bool regular = f->ip->entry.type == INODE_REGULAR;
    inodes.unlock(f->ip);
    if (!regular)
        return -EINVAL;

    /* Flush dirty MAP_SHARED aliases, including mappings in other processes.
     * The cache transaction checkpoints before return; this teaching block
     * device has no separate hardware flush command. */
    return shared_page_sync_inode(f->ip);
}

define_syscall(fsync, int fd)
{
    return sync_fd(fd);
}

define_syscall(fdatasync, int fd)
{
    return sync_fd(fd);
}

int truncate_open_inode(Inode *ip, usize size)
{
    unalertable_acquire_sleeplock(&ip->write_lock);
    unalertable_acquire_sleeplock(&ip->lock);
    usize old_size = ip->entry.num_bytes;
    release_sleeplock(&ip->lock);

    int ret = shared_page_sync_inode_locked(ip, MIN(old_size, size));
    if (ret != 0) {
        release_sleeplock(&ip->write_lock);
        return ret;
    }
    OpContext ctx;
    bcache.begin_op(&ctx);
    inodes.lock(ip);
    ret = ip->entry.type == INODE_REGULAR
              ? inodes.truncate(&ctx, ip, size)
              : -EINVAL;
    inodes.unlock(ip);
    bcache.end_op(&ctx);
    if (ret == 0)
        shared_page_truncate(ip, old_size, size);
    release_sleeplock(&ip->write_lock);
    return ret == 0 && block_device_failed() ? -EIO : ret;
}

define_syscall(ftruncate, int fd, u64 length)
{
    if (block_device_failed())
        return -EIO;
    File *f = fd2file(fd);
    if (f == NULL)
        return -EBADF;
    if ((i64)length < 0)
        return -EINVAL;
    if (f->type != FD_INODE)
        return -EINVAL;
    inodes.lock(f->ip);
    InodeType type = f->ip->entry.type;
    inodes.unlock(f->ip);
    if (type != INODE_REGULAR)
        return -EINVAL;
    if (!f->writable)
        return -EBADF;
    if (length > INODE_MAX_BYTES)
        return -EFBIG;

    acquire_sleeplock(&f->lock);
    int ret = truncate_open_inode(f->ip, length);
    release_sleeplock(&f->lock);
    return ret;
}

define_syscall(truncate, const char *path, u64 length)
{
    if (block_device_failed())
        return -EIO;
    char kpath[256];
    int path_result = copy_path(path, kpath, sizeof(kpath));
    if (path_result != 0)
        return path_result;
    if ((i64)length < 0)
        return -EINVAL;
    if (length > INODE_MAX_BYTES)
        return -EFBIG;

    unalertable_acquire_sleeplock(&fs_namespace_lock);
    int path_error = 0;
    Inode *ip = namei_at_status(NULL, kpath, NULL, &path_error);
    release_sleeplock(&fs_namespace_lock);
    if (ip == NULL)
        return path_error;
    if (ip->entry.type != INODE_REGULAR) {
        inodes.unlock(ip);
        inodes.put(NULL, ip);
        return -EINVAL;
    }
    inodes.unlock(ip);
    int ret = truncate_open_inode(ip, length);
    inodes.put(NULL, ip);
    return ret;
}

define_syscall(getcwd, char *buffer, usize size)
{
    if (buffer == NULL || size == 0)
        return -EINVAL;

    const usize path_capacity = PAGE_SIZE / 2;
    unalertable_acquire_sleeplock(&fs_namespace_lock);
    char *path = kalloc(path_capacity);
    if (path == NULL) {
        release_sleeplock(&fs_namespace_lock);
        return -ENOMEM;
    }
    memset(path, 0, path_capacity);
    Inode *cur = inodes.share(thisproc()->cwd);
    if (cur == NULL) {
        kfree(path);
        release_sleeplock(&fs_namespace_lock);
        return -ENOENT;
    }
    int ret = 0;
    inodes.lock(cur);
    bool cur_locked = true;
    for (;;) {
        if (cur->inode_no == ROOT_INODE_NO) {
            if (path[0] == 0)
                path[0] = '/', path[1] = 0;
            break;
        }
        if (cur->entry.type != INODE_DIRECTORY) {
            ret = -ENOTDIR;
            break;
        }
        if (cur->entry.num_links == 0) {
            ret = -ENOENT;
            break;
        }

        usize child_no = cur->inode_no;
        DirEntry dotdot;
        if (inodes.read(cur, (u8 *)&dotdot, sizeof(DirEntry), sizeof(dotdot)) !=
            sizeof(dotdot)) {
            ret = -ENOENT;
            break;
        }
        inodes.unlock(cur);
        cur_locked = false;
        Inode *parent = inodes.get(dotdot.inode_no);
        if (parent == NULL) {
            ret = -ENOMEM;
            break;
        }
        inodes.lock(parent);
        if (parent->entry.type != INODE_DIRECTORY || parent->inode_no == child_no) {
            inodes.unlock(parent);
            inodes.put(NULL, parent);
            ret = -ENOENT;
            break;
        }

        char name[FILE_NAME_MAX_LENGTH];
        bool found = false;
        for (usize off = 0; off + sizeof(DirEntry) <= parent->entry.num_bytes;
             off += sizeof(DirEntry)) {
            DirEntry entry;
            if (inodes.read(parent, (u8 *)&entry, off, sizeof(entry)) !=
                sizeof(entry))
                break;
            if (off >= 2 * sizeof(DirEntry) && entry.inode_no == child_no) {
                memcpy(name, entry.name, sizeof(name));
                found = true;
                break;
            }
        }
        if (!found) {
            inodes.unlock(parent);
            inodes.put(NULL, parent);
            ret = -ENOENT;
            break;
        }
        usize name_len = 0;
        while (name_len < sizeof(name) && name[name_len] != 0)
            name_len++;
        usize path_len = strlen(path);
        if (name_len == 0 || name_len == sizeof(name) ||
            path_len + name_len + 2 > path_capacity) {
            inodes.unlock(parent);
            inodes.put(NULL, parent);
            ret = -ERANGE;
            break;
        }
        memmove(path + name_len + 1, path, path_len + 1);
        path[0] = '/';
        memcpy(path + 1, name, name_len);
        inodes.put(NULL, cur);
        cur = parent;
        cur_locked = true;
    }
    if (cur_locked)
        inodes.unlock(cur);
    inodes.put(NULL, cur);
    if (ret != 0) {
        kfree(path);
        release_sleeplock(&fs_namespace_lock);
        return ret;
    }
    release_sleeplock(&fs_namespace_lock);

    usize length = strlen(path) + 1;
    if (size < length) {
        kfree(path);
        return -ERANGE;
    }
    if (!user_writeable(buffer, length)) {
        kfree(path);
        return -EFAULT;
    }
    if (copyout(&thisproc()->pgdir, buffer, path, length) != 0) {
        kfree(path);
        return -EFAULT;
    }
    kfree(path);
    return length;
}

static void fill_statfs(struct statfs *st)
{
    struct os_stats_v1 stats = {0};
    fs_stats_fill(&stats);
    memset(st, 0, sizeof(*st));
    st->f_type = 0x4f534c46; /* "OSLF": teaching OS log filesystem */
    st->f_bsize = BLOCK_SIZE;
    st->f_frsize = BLOCK_SIZE;
    st->f_blocks = stats.blocks_total;
    st->f_bfree = stats.blocks_free;
    st->f_bavail = stats.blocks_free;
    st->f_files = stats.inodes_total;
    st->f_ffree = stats.inodes_free;
    st->f_namelen = FILE_NAME_MAX_LENGTH - 1;
}

define_syscall(statfs, const char *path, struct statfs *st)
{
    char kpath[256];
    int path_result = copy_path(path, kpath, sizeof(kpath));
    if (path_result != 0)
        return path_result;
    if (!user_writeable(st, sizeof(*st)))
        return -EFAULT;
    unalertable_acquire_sleeplock(&fs_namespace_lock);
    int path_error = 0;
    Inode *ip = namei_at_status(NULL, kpath, NULL, &path_error);
    release_sleeplock(&fs_namespace_lock);
    if (ip == NULL)
        return path_error;
    inodes.unlock(ip);
    inodes.put(NULL, ip);
    struct statfs snapshot;
    fill_statfs(&snapshot);
    return copyout(&thisproc()->pgdir, st, &snapshot, sizeof(snapshot))
               ? -EFAULT : 0;
}

define_syscall(fstatfs, int fd, struct statfs *st)
{
    File *f = fd2file(fd);
    if (f == NULL)
        return -EBADF;
    if (f->type != FD_INODE || !user_writeable(st, sizeof(*st)))
        return f->type != FD_INODE ? -EINVAL : -EFAULT;
    struct statfs snapshot;
    fill_statfs(&snapshot);
    return copyout(&thisproc()->pgdir, st, &snapshot, sizeof(snapshot))
               ? -EFAULT : 0;
}

static bool bad_final_name(const char *name)
{
    return name[0] == 0 ||
           strncmp(name, ".", FILE_NAME_MAX_LENGTH) == 0 ||
           strncmp(name, "..", FILE_NAME_MAX_LENGTH) == 0;
}

define_syscall(linkat, int olddirfd, const char *oldpath,
               int newdirfd, const char *newpath, int flags)
{
    if (block_device_failed())
        return -EIO;
    if (flags & ~AT_SYMLINK_FOLLOW)
        return -EINVAL;
    char oldnamepath[256], newnamepath[256];
    int path_result = copy_path(oldpath, oldnamepath, sizeof(oldnamepath));
    if (path_result == 0)
        path_result = copy_path(newpath, newnamepath, sizeof(newnamepath));
    if (path_result != 0)
        return path_result;
    int oldcheck = validate_at_dirfd(olddirfd, oldnamepath);
    if (oldcheck != 0)
        return oldcheck;
    int newcheck = validate_at_dirfd(newdirfd, newnamepath);
    if (newcheck != 0)
        return newcheck;

    unalertable_acquire_sleeplock(&fs_namespace_lock);
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *oldbase = at_base(olddirfd, oldnamepath);
    Inode *newbase = at_base(newdirfd, newnamepath);
    Inode *src = namei_at(oldbase, oldnamepath, &ctx);
    if (src == NULL) {
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -ENOENT;
    }
    if (src->entry.type == INODE_DIRECTORY) {
        inodes.unlock(src);
        inodes.put(&ctx, src);
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -EISDIR;
    }
    inodes.unlock(src);

    char name[FILE_NAME_MAX_LENGTH];
    Inode *dp = nameiparent_at(newbase, newnamepath, name, &ctx);
    if (dp == NULL || bad_final_name(name)) {
        if (dp != NULL) {
            inodes.unlock(dp);
            inodes.put(&ctx, dp);
        }
        inodes.put(&ctx, src);
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -ENOENT;
    }
    if (inodes.lookup(dp, name, NULL) != 0) {
        inodes.unlock(dp);
        inodes.put(&ctx, dp);
        inodes.put(&ctx, src);
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -EEXIST;
    }

    inodes.lock(src);
    if (src->entry.num_links == (u16)-1) {
        inodes.unlock(src);
        inodes.unlock(dp);
        inodes.put(&ctx, src);
        inodes.put(&ctx, dp);
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -EMLINK;
    }
    if (inodes.insert(&ctx, dp, name, src->inode_no) == (usize)-1) {
        inodes.unlock(src);
        inodes.unlock(dp);
        inodes.put(&ctx, src);
        inodes.put(&ctx, dp);
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -ENOSPC;
    }
    src->entry.num_links++;
    inodes.sync(&ctx, src, true);
    inodes.unlock(src);
    inodes.unlock(dp);
    inodes.put(&ctx, src);
    inodes.put(&ctx, dp);
    bcache.end_op(&ctx);
    release_sleeplock(&fs_namespace_lock);
    return 0;
}

static int rename_would_cycle(Inode *new_parent, usize source_no)
{
    Inode *cur = inodes.share(new_parent);
    if (cur == NULL)
        return -ENOMEM;
    usize remaining = get_super_block()->num_inodes;
    inodes.lock(cur);
    while (cur->inode_no != ROOT_INODE_NO) {
        if (remaining-- == 0 || cur->inode_no == source_no) {
            inodes.unlock(cur);
            inodes.put(NULL, cur);
            return 1;
        }
        DirEntry dotdot;
        if (cur->entry.type != INODE_DIRECTORY ||
            inodes.read(cur, (u8 *)&dotdot, sizeof(DirEntry), sizeof(dotdot)) !=
                sizeof(dotdot) || dotdot.inode_no == cur->inode_no) {
            inodes.unlock(cur);
            inodes.put(NULL, cur);
            return 1;
        }
        inodes.unlock(cur);
        usize parent_no = dotdot.inode_no;
        inodes.put(NULL, cur);
        cur = inodes.get(parent_no);
        if (cur == NULL)
            return -ENOMEM;
        inodes.lock(cur);
    }
    inodes.unlock(cur);
    inodes.put(NULL, cur);
    return 0;
}

define_syscall(renameat, int olddirfd, const char *oldpath,
               int newdirfd, const char *newpath)
{
    if (block_device_failed())
        return -EIO;
    char oldnamepath[256], newnamepath[256];
    int path_result = copy_path(oldpath, oldnamepath, sizeof(oldnamepath));
    if (path_result == 0)
        path_result = copy_path(newpath, newnamepath, sizeof(newnamepath));
    if (path_result != 0)
        return path_result;
    int oldcheck = validate_at_dirfd(olddirfd, oldnamepath);
    if (oldcheck != 0)
        return oldcheck;
    int newcheck = validate_at_dirfd(newdirfd, newnamepath);
    if (newcheck != 0)
        return newcheck;

    unalertable_acquire_sleeplock(&fs_namespace_lock);
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *oldbase = at_base(olddirfd, oldnamepath);
    Inode *newbase = at_base(newdirfd, newnamepath);
    char oldname[FILE_NAME_MAX_LENGTH], newname[FILE_NAME_MAX_LENGTH];
    int result;
    Inode *old_dp = nameiparent_at_status(oldbase, oldnamepath, oldname, &ctx,
                                          &result);
    Inode *new_dp = NULL;
    if (old_dp != NULL) {
        inodes.unlock(old_dp);
        new_dp = nameiparent_at_status(newbase, newnamepath, newname, &ctx,
                                       &result);
        if (new_dp != NULL)
            inodes.unlock(new_dp);
    }
    Inode *src = NULL, *dst = NULL;
    bool old_locked = false, new_locked = false;
    bool src_locked = false, dst_locked = false;
    if (old_dp == NULL || new_dp == NULL)
        goto rename_done;
    if (bad_final_name(oldname) || bad_final_name(newname)) {
        result = -EINVAL;
        goto rename_done;
    }

    inodes.lock(old_dp);
    usize source_no = inodes.lookup(old_dp, oldname, NULL);
    inodes.unlock(old_dp);
    if (source_no == 0) {
        result = -ENOENT;
        goto rename_done;
    }
    src = inodes.get(source_no);
    if (src == NULL) {
        result = -ENOMEM;
        goto rename_done;
    }
    inodes.lock(src);
    src_locked = true;
    bool source_is_dir = src->entry.type == INODE_DIRECTORY;
    if (!source_is_dir && (oldnamepath[strlen(oldnamepath) - 1] == '/' ||
                           newnamepath[strlen(newnamepath) - 1] == '/')) {
        result = -ENOTDIR;
        goto rename_done;
    }
    if (source_no == ROOT_INODE_NO) {
        result = -EBUSY;
        goto rename_done;
    }
    inodes.unlock(src);
    src_locked = false;
    if (source_is_dir) {
        int cycle = rename_would_cycle(new_dp, source_no);
        if (cycle != 0) {
            result = cycle < 0 ? cycle : -EINVAL;
            goto rename_done;
        }
    }

    if (old_dp == new_dp) {
        inodes.lock(old_dp);
        old_locked = true;
        new_locked = true;
    } else if (old_dp->inode_no < new_dp->inode_no) {
        inodes.lock(old_dp);
        old_locked = true;
        inodes.lock(new_dp);
        new_locked = true;
    } else {
        inodes.lock(new_dp);
        new_locked = true;
        inodes.lock(old_dp);
        old_locked = true;
    }
    usize old_index, new_index;
    if (inodes.lookup(old_dp, oldname, &old_index) != source_no) {
        result = -ENOENT;
        goto rename_done;
    }
    usize dest_no = inodes.lookup(new_dp, newname, &new_index);
    if (dest_no == source_no) {
        result = 0;
        goto rename_done;
    }
    /* Moving a child onto its own parent would reacquire a held lock. */
    if (dest_no == old_dp->inode_no || dest_no == new_dp->inode_no) {
        result = source_is_dir ? -ENOTEMPTY : -EISDIR;
        goto rename_done;
    }
    inodes.lock(src);
    src_locked = true;
    if (dest_no != 0) {
        dst = inodes.get(dest_no);
        if (dst == NULL) {
            result = -ENOMEM;
            goto rename_done;
        }
        inodes.lock(dst);
        dst_locked = true;
        if (src->entry.type == INODE_DIRECTORY &&
            dst->entry.type != INODE_DIRECTORY) {
            result = -ENOTDIR;
            goto rename_done;
        }
        if (src->entry.type != INODE_DIRECTORY &&
            dst->entry.type == INODE_DIRECTORY) {
            result = -EISDIR;
            goto rename_done;
        }
        if (dst->entry.type == INODE_DIRECTORY && !bonus_dir_empty(dst)) {
            result = -ENOTEMPTY;
            goto rename_done;
        }
    }
    /* Check the existing slot before publishing either directory change. */
    DirEntry dotdot;
    if (source_is_dir && old_dp != new_dp) {
        if (dst == NULL && new_dp->entry.num_links == (u16)-1) {
            result = -EMLINK;
            goto rename_done;
        }
        if (inodes.read(src, (u8 *)&dotdot, sizeof(DirEntry), sizeof(dotdot)) !=
                sizeof(dotdot) || dotdot.inode_no != old_dp->inode_no) {
            result = -EIO;
            goto rename_done;
        }
    }

    if (dest_no != 0) {
        DirEntry replacement;
        if (inodes.read(new_dp, (u8 *)&replacement,
                        new_index * sizeof(replacement), sizeof(replacement)) !=
            sizeof(replacement)) {
            result = -EIO;
            goto rename_done;
        }
        replacement.inode_no = source_no;
        if (inodes.write(&ctx, new_dp, (u8 *)&replacement,
                         new_index * sizeof(replacement), sizeof(replacement)) !=
            sizeof(replacement)) {
            result = -ENOSPC;
            goto rename_done;
        }
    } else if (old_dp == new_dp) {
        DirEntry replacement;
        memset(&replacement, 0, sizeof(replacement));
        replacement.inode_no = source_no;
        strncpy(replacement.name, newname, sizeof(replacement.name));
        if (inodes.write(&ctx, old_dp, (u8 *)&replacement,
                         old_index * sizeof(replacement), sizeof(replacement)) !=
            sizeof(replacement)) {
            result = -ENOSPC;
            goto rename_done;
        }
    } else if (inodes.insert(&ctx, new_dp, newname, source_no) == (usize)-1) {
        result = -ENOSPC;
        goto rename_done;
    }

    if (dest_no != 0) {
        if (dst->entry.type == INODE_DIRECTORY) {
            dst->entry.num_links = 0;
            new_dp->entry.num_links--;
            inodes.sync(&ctx, new_dp, true);
        } else {
            dst->entry.num_links--;
        }
        inodes.sync(&ctx, dst, true);
    }
    if (old_dp != new_dp || dest_no != 0)
        inodes.remove(&ctx, old_dp, old_index);
    if (src->entry.type == INODE_DIRECTORY && old_dp != new_dp) {
        dotdot.inode_no = new_dp->inode_no;
        if (inodes.write(&ctx, src, (u8 *)&dotdot, sizeof(DirEntry),
                         sizeof(dotdot)) != sizeof(dotdot)) {
            result = -ENOSPC;
            goto rename_done;
        }
        old_dp->entry.num_links--;
        new_dp->entry.num_links++;
        inodes.sync(&ctx, old_dp, true);
        inodes.sync(&ctx, new_dp, true);
    }

rename_done:
    if (dst_locked)
        inodes.unlock(dst);
    if (src_locked)
        inodes.unlock(src);
    if (old_locked && new_locked && old_dp != new_dp &&
        old_dp->inode_no < new_dp->inode_no) {
        inodes.unlock(new_dp);
        inodes.unlock(old_dp);
    } else {
        if (old_locked)
            inodes.unlock(old_dp);
        if (new_locked && new_dp != old_dp)
            inodes.unlock(new_dp);
    }
    if (dst != NULL)
        inodes.put(&ctx, dst);
    if (src != NULL)
        inodes.put(&ctx, src);
    if (old_dp != NULL)
        inodes.put(&ctx, old_dp);
    if (new_dp != NULL)
        inodes.put(&ctx, new_dp);
    bcache.end_op(&ctx);
    release_sleeplock(&fs_namespace_lock);
    return result;
}

static void release_reserved_fd(int fd, File *f)
{
    Proc *p = thisproc();
    p->oftable.fd[fd] = NULL;
    p->oftable.fdflags[fd] = 0;
    file_close(f);
}

define_syscall(newfstatat, int dirfd, const char *path, struct stat *st,
               int flags)
{
    char kpath[256];
    int path_result = copy_path(path, kpath, sizeof(kpath));
    if (path_result != 0)
        return path_result;
    if (!user_writeable(st, sizeof(*st)))
        return -EFAULT;
    if (flags & ~AT_SYMLINK_NOFOLLOW)
        return -EINVAL;
    int dirfd_result = validate_at_dirfd(dirfd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;
    unalertable_acquire_sleeplock(&fs_namespace_lock);
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -EBADF;
    }
    int path_error = 0;
    Inode *ip = namei_at_status(base, kpath, &ctx, &path_error);
    if (ip == NULL) {
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return path_error;
    }
    struct stat snapshot;
    stati(ip, &snapshot);
    inodes.unlock(ip);
    inodes.put(&ctx, ip);
    bcache.end_op(&ctx);
    release_sleeplock(&fs_namespace_lock);
    return copyout(&thisproc()->pgdir, st, &snapshot, sizeof(snapshot))
               ? -EFAULT : 0;
}

int copy_path(const char *path, char *buf, usize size)
{
    if (path == NULL || size == 0)
        return -EFAULT;
    for (usize i = 0; i < size; i++) {
        if (!user_readable(path + i, 1))
            return -EFAULT;
        buf[i] = path[i];
        if (buf[i] == 0)
            return 0;
    }
    return -ENAMETOOLONG;
}

/* Resolve a dirfd for the *at calls. Absolute paths ignore it. The returned
 * inode is borrowed from the descriptor, which stays open for this syscall. */
Inode *at_base(int dirfd, const char *path)
{
    if (*path == '/' || dirfd == AT_FDCWD)
        return NULL;
    File *f = fd2file(dirfd);
    if (f == NULL || f->type != FD_INODE)
        return NULL;
    inodes.lock(f->ip);
    if (f->ip->entry.type != INODE_DIRECTORY) {
        inodes.unlock(f->ip);
        return NULL;
    }
    inodes.unlock(f->ip);
    return f->ip;
}

#ifndef AT_REMOVEDIR
#define AT_REMOVEDIR 0x200
#endif

define_syscall(unlinkat, int fd, const char *path, int flag)
{
    if (block_device_failed())
        return -EIO;
    if (flag & ~AT_REMOVEDIR)
        return -EINVAL;
    char kpath[256];
    int path_result = copy_path(path, kpath, sizeof(kpath));
    if (path_result != 0)
        return path_result;
    int dirfd_result = validate_at_dirfd(fd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;
    unalertable_acquire_sleeplock(&fs_namespace_lock);
    Inode *base = at_base(fd, kpath);
    if (base == NULL && kpath[0] != '/' && fd != AT_FDCWD) {
        release_sleeplock(&fs_namespace_lock);
        return -EBADF;
    }
    Inode *ip, *dp;
    char name[FILE_NAME_MAX_LENGTH];
    usize index;
    int error = -EINVAL;
    OpContext ctx;
    bcache.begin_op(&ctx);
    if ((dp = nameiparent_at(base, kpath, name, &ctx)) == 0) {
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -ENOENT;
    }

    /* nameiparent() returns dp with its sleeplock already held. */

    // Cannot unlink "." or "..".
    if (strncmp(name, ".", FILE_NAME_MAX_LENGTH) == 0 ||
        strncmp(name, "..", FILE_NAME_MAX_LENGTH) == 0)
        goto bad;

    usize inumber = inodes.lookup(dp, name, &index);
    if (inumber == 0) {
        error = -ENOENT;
        goto bad;
    }
    ip = inodes.get(inumber);
    if (ip == NULL) {
        error = -ENOMEM;
        goto bad;
    }
    inodes.lock(ip);

    if (ip->entry.num_links < 1)
        PANIC();
    if (ip->entry.type == INODE_DIRECTORY) {
        if (!(flag & AT_REMOVEDIR)) {
            error = -EISDIR;
            inodes.unlock(ip);
            inodes.put(&ctx, ip);
            goto bad;
        }
        if (!bonus_dir_empty(ip)) {
            error = -ENOTEMPTY;
            inodes.unlock(ip);
            inodes.put(&ctx, ip);
            goto bad;
        }
    } else if (flag & AT_REMOVEDIR) {
        error = -ENOTDIR;
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        goto bad;
    }

    inodes.remove(&ctx, dp, index);
    if (ip->entry.type == INODE_DIRECTORY) {
        dp->entry.num_links--;
        ip->entry.num_links = 0;
        inodes.sync(&ctx, dp, true);
    } else {
        ip->entry.num_links--;
    }
    inodes.unlock(dp);
    inodes.put(&ctx, dp);
    inodes.sync(&ctx, ip, true);
    inodes.unlock(ip);
    inodes.put(&ctx, ip);
    bcache.end_op(&ctx);
    release_sleeplock(&fs_namespace_lock);
    return 0;

bad:
    inodes.unlock(dp);
    inodes.put(&ctx, dp);
    bcache.end_op(&ctx);
    release_sleeplock(&fs_namespace_lock);
    return error;
}

/**
    @brief create an inode at `path` with `type`.

    If the inode exists, just return it.

    If `type` is directory, you should also create "." and ".." entries and link
   them with the new inode.

    @note BE careful of handling error! You should clean up ALL the resources
   you allocated and free ALL acquired locks when error occurs. e.g. if you
   allocate a new inode "/my/dir", but failed to create ".", you should free the
   inode "/my/dir" before return.

    @see `nameiparent` will find the parent directory of `path`.

    @return Inode* the created inode, or NULL if failed.
 */
static Inode *create_at(Inode *base, const char *path, short type, short major,
                        short minor, OpContext *ctx, bool *created,
                        int *error)
{
    if (created != NULL)
        *created = false;
    if (error != NULL)
        *error = -ENOENT;
    char name[FILE_NAME_MAX_LENGTH + 1];
    Inode *dp = nameiparent_at(base, path, name, ctx);
    if (dp == NULL || name[0] == 0) {
        if (error != NULL && dp != NULL)
            *error = -ENAMETOOLONG;
        if (dp != NULL) {
            inodes.unlock(dp);
            inodes.put(ctx, dp);
        }
        return NULL;
    }

    /* nameiparent_at() returns dp with its sleeplock already held. */
    if (dp->entry.num_links == 0) {
        if (error != NULL)
            *error = -ENOENT;
        inodes.unlock(dp);
        inodes.put(ctx, dp);
        return NULL;
    }
    usize found = inodes.lookup(dp, name, NULL);
    if (found != 0) {
        Inode *ip = inodes.get(found);
        if (ip == NULL) {
            if (error != NULL)
                *error = -ENOMEM;
            inodes.unlock(dp);
            inodes.put(ctx, dp);
            return NULL;
        }
        inodes.unlock(dp);
        inodes.put(ctx, dp);
        /* Release the parent before locking the target. `.` and `..` can
         * resolve to the same inode as dp, so the opposite order self-deadlocks. */
        inodes.lock(ip);
        if (error != NULL)
            *error = 0;
        return ip;
    }

    usize ino = inodes.alloc(ctx, type);
    if (ino == 0) {
        if (error != NULL)
            *error = -ENOSPC;
        inodes.unlock(dp);
        inodes.put(ctx, dp);
        return NULL;
    }
    Inode *ip = inodes.get(ino);
    if (ip == NULL) {
        inodes.discard_alloc(ctx, ino);
        inodes.unlock(dp);
        inodes.put(ctx, dp);
        if (error != NULL)
            *error = -ENOMEM;
        return NULL;
    }
    inodes.lock(ip);
    ip->entry.type = type;
    ip->entry.major = major;
    ip->entry.minor = minor;
    ip->entry.num_links = type == INODE_DIRECTORY ? 2 : 1;
    inodes.sync(ctx, ip, true);

    usize parent_index = inodes.insert(ctx, dp, name, ino);
    if (parent_index == (usize)-1)
        goto fail;
    if (type == INODE_DIRECTORY) {
        if (inodes.insert(ctx, ip, ".", ino) == (usize)-1 ||
            inodes.insert(ctx, ip, "..", dp->inode_no) == (usize)-1)
            goto fail_parent;
        dp->entry.num_links++;
        inodes.sync(ctx, dp, true);
    }
    inodes.sync(ctx, ip, true);
    /* Return with the inode locked, matching namei_at(). Callers uniformly
     * validate metadata and release the lock exactly once. */
    inodes.unlock(dp);
    inodes.put(ctx, dp);
    if (created != NULL)
        *created = true;
    if (error != NULL)
        *error = 0;
    return ip;

fail_parent:
    inodes.remove(ctx, dp, parent_index);
fail:
    ip->entry.num_links = 0;
    inodes.sync(ctx, ip, true);
    inodes.unlock(ip);
    inodes.put(ctx, ip); /* nlink == 0: releases any blocks and the inode */
    inodes.unlock(dp);
    inodes.put(ctx, dp);
    if (error != NULL)
        *error = -ENOSPC;
    return NULL;
}

define_syscall(openat, int dirfd, const char *path, int omode)
{
    if ((omode & (O_CREAT | O_TRUNC)) && block_device_failed())
        return -EIO;
    char kpath[256];
    int path_result = copy_path(path, kpath, sizeof(kpath));
    if (path_result != 0)
        return path_result;
    int acc = omode & O_ACCMODE;
    if (acc > O_RDWR)
        return -EINVAL;
    /* O_LARGEFILE/O_NOCTTY are harmless; O_NOFOLLOW is naturally satisfied
     * because this filesystem has no symbolic links. Reject unsupported flags. */
    int supported = O_ACCMODE | O_CREAT | O_EXCL | O_TRUNC | O_APPEND |
                    O_NONBLOCK | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW |
                    O_NOCTTY | O_LARGEFILE | O_SYNC | O_DSYNC;
    if (omode & ~supported)
        return -EINVAL;
    if ((omode & O_EXCL) && !(omode & O_CREAT))
        return -EINVAL;
    if ((omode & O_CREAT) && (omode & O_DIRECTORY))
        return -EINVAL;
    if ((omode & O_CREAT) && kpath[0] != 0 &&
        kpath[strlen(kpath) - 1] == '/')
        return -ENOENT;
    int dirfd_result = validate_at_dirfd(dirfd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;

    /* Reserve both scarce resources before create/truncate can mutate the
     * filesystem. Same-process syscall concurrency is not supported. */
    File *f = file_alloc();
    if (f == NULL)
        return -ENFILE;
    int fd = fdalloc(f);
    if (fd < 0) {
        file_close(f);
        return -EMFILE;
    }
    unalertable_acquire_sleeplock(&fs_namespace_lock);

    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        release_reserved_fd(fd, f);
        release_sleeplock(&fs_namespace_lock);
        return -EBADF;
    }

    Inode *ip;
    bool created = false;
    int create_error = -ENOENT;
    if (omode & O_CREAT) {
        ip = create_at(base, kpath, INODE_REGULAR, 0, 0, &ctx, &created,
                       &create_error);
        if (ip == NULL) {
            bcache.end_op(&ctx);
            release_reserved_fd(fd, f);
            release_sleeplock(&fs_namespace_lock);
            return create_error;
        }
        if ((omode & O_EXCL) && !created) {
            inodes.unlock(ip);
            inodes.put(&ctx, ip);
            bcache.end_op(&ctx);
            release_reserved_fd(fd, f);
            release_sleeplock(&fs_namespace_lock);
            return -EEXIST;
        }
    } else {
        int path_error = 0;
        ip = namei_at_status(base, kpath, &ctx, &path_error);
        if (ip == NULL) {
            bcache.end_op(&ctx);
            release_reserved_fd(fd, f);
            release_sleeplock(&fs_namespace_lock);
            return path_error;
        }
    }

    /* Both namei_at() and create_at() return a locked inode. */
    if ((omode & O_DIRECTORY) && ip->entry.type != INODE_DIRECTORY) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        release_reserved_fd(fd, f);
        release_sleeplock(&fs_namespace_lock);
        return -ENOTDIR;
    }
    if (ip->entry.type == INODE_DIRECTORY && acc != O_RDONLY) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        release_reserved_fd(fd, f);
        release_sleeplock(&fs_namespace_lock);
        return -EISDIR;
    }
    if ((omode & O_TRUNC) && acc != O_RDONLY &&
        ip->entry.type == INODE_REGULAR) {
        inodes.unlock(ip);
        bcache.end_op(&ctx);
        int truncate_result = truncate_open_inode(ip, 0);
        if (truncate_result != 0) {
            inodes.put(NULL, ip);
            release_reserved_fd(fd, f);
            release_sleeplock(&fs_namespace_lock);
            return truncate_result;
        }
    } else {
        inodes.unlock(ip);
        bcache.end_op(&ctx);
    }

    f->type = FD_INODE;
    f->ip = ip;
    f->off = 0;
    f->readable = acc != O_WRONLY;
    f->writable = acc == O_WRONLY || acc == O_RDWR;
    f->flags = omode & (O_ACCMODE | O_APPEND | O_NONBLOCK | O_SYNC | O_DSYNC);
    if (omode & O_CLOEXEC)
        thisproc()->oftable.fdflags[fd] = FD_CLOEXEC;
    release_sleeplock(&fs_namespace_lock);
    return fd;
}

define_syscall(mkdirat, int dirfd, const char *path, int mode)
{
    if (block_device_failed())
        return -EIO;
    (void)mode; /* The teaching filesystem does not persist permissions. */
    char kpath[256];
    int path_result = copy_path(path, kpath, sizeof(kpath));
    if (path_result != 0)
        return path_result;
    int dirfd_result = validate_at_dirfd(dirfd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;
    unalertable_acquire_sleeplock(&fs_namespace_lock);
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -EBADF;
    }
    bool created;
    int create_error = -ENOENT;
    Inode *ip = create_at(base, kpath, INODE_DIRECTORY, 0, 0, &ctx, &created,
                          &create_error);
    if (ip == NULL) {
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return create_error;
    }
    if (!created) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -EEXIST;
    }
    inodes.unlock(ip);
    inodes.put(&ctx, ip);
    bcache.end_op(&ctx);
    release_sleeplock(&fs_namespace_lock);
    return 0;
}

define_syscall(mknodat, int dirfd, const char *path, mode_t mode, dev_t dev)
{
    if (block_device_failed())
        return -EIO;
    (void)mode; /* Device major/minor fully describe this inode type. */
    char kpath[256];
    int path_result = copy_path(path, kpath, sizeof(kpath));
    if (path_result != 0)
        return path_result;
    int dirfd_result = validate_at_dirfd(dirfd, kpath);
    if (dirfd_result != 0)
        return dirfd_result;
    unalertable_acquire_sleeplock(&fs_namespace_lock);
    unsigned int ma = major(dev);
    unsigned int mi = minor(dev);
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *base = at_base(dirfd, kpath);
    if (base == NULL && kpath[0] != '/' && dirfd != AT_FDCWD) {
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -EBADF;
    }
    bool created;
    int create_error = -ENOENT;
    Inode *ip = create_at(base, kpath, INODE_DEVICE, (short)ma, (short)mi,
                          &ctx, &created, &create_error);
    if (ip == NULL) {
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return create_error;
    }
    if (!created) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -EEXIST;
    }
    inodes.unlock(ip);
    inodes.put(&ctx, ip);
    bcache.end_op(&ctx);
    release_sleeplock(&fs_namespace_lock);
    return 0;
}

define_syscall(chdir, const char *path)
{
    char kpath[256];
    int path_result = copy_path(path, kpath, sizeof(kpath));
    if (path_result != 0)
        return path_result;
    unalertable_acquire_sleeplock(&fs_namespace_lock);
    OpContext ctx;
    bcache.begin_op(&ctx);
    int error;
    Inode *ip = namei_at_status(NULL, kpath, &ctx, &error);
    if (ip == NULL) {
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return error;
    }
    if (ip->entry.type != INODE_DIRECTORY) {
        inodes.unlock(ip);
        inodes.put(&ctx, ip);
        bcache.end_op(&ctx);
        release_sleeplock(&fs_namespace_lock);
        return -ENOTDIR;
    }
    /* Drop the sleeplock namei() left held before installing cwd. Keep the
     * transaction alive while putting an old, possibly unlinked cwd inode. */
    inodes.unlock(ip);
    Proc *p = thisproc();
    if (p->cwd != NULL)
        inodes.put(&ctx, p->cwd);
    p->cwd = ip;
    bcache.end_op(&ctx);
    release_sleeplock(&fs_namespace_lock);
    return 0;
}
