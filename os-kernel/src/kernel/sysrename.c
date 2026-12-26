#include <errno.h>
#include <fcntl.h>

#include <common/defines.h>
#include <common/string.h>
#include <fs/block_device.h>
#include <fs/cache.h>
#include <fs/file.h>
#include <fs/inode.h>
#include <kernel/proc.h>
#include <kernel/sched.h>
#include <kernel/syscall.h>

static SleepLock rename_lock;
define_early_init(rename_lock)
{
    init_sleeplock(&rename_lock);
}

static int copy_rename_path(const char *path, char *buffer, usize size)
{
    for (usize i = 0; i < size; i++) {
        if (!user_readable(path + i, 1))
            return -EFAULT;
        buffer[i] = path[i];
        if (!buffer[i])
            return 0;
    }
    return -ENAMETOOLONG;
}

static File *rename_fd2file(int fd)
{
    if (fd < 0 || fd >= NOFILE)
        return NULL;
    File *f = thisproc()->oftable.fd[fd];
    return f && f->ref > 0 ? f : NULL;
}

static int validate_rename_dirfd(int dirfd, const char *path)
{
    if (*path == '/' || dirfd == AT_FDCWD)
        return 0;
    File *f = rename_fd2file(dirfd);
    if (!f)
        return -EBADF;
    if (f->type != FD_INODE)
        return -ENOTDIR;
    inodes.lock(f->ip);
    bool directory = f->ip->entry.type == INODE_DIRECTORY;
    inodes.unlock(f->ip);
    return directory ? 0 : -ENOTDIR;
}

/* Returned inode is borrowed from dirfd or cwd. */
static Inode *rename_base(int dirfd, const char *path)
{
    if (*path == '/' || dirfd == AT_FDCWD)
        return NULL;
    File *f = rename_fd2file(dirfd);
    if (!f || f->type != FD_INODE)
        return NULL;
    inodes.lock(f->ip);
    bool directory = f->ip->entry.type == INODE_DIRECTORY;
    inodes.unlock(f->ip);
    return directory ? f->ip : NULL;
}

static Inode *rename_parent(Inode *child)
{
    DirEntry dotdot;
    inodes.lock(child);
    bool directory = child->entry.type == INODE_DIRECTORY &&
                     child->entry.num_links &&
                     inodes.read(child, (u8 *)&dotdot, sizeof(DirEntry),
                                 sizeof(dotdot)) == sizeof(dotdot);
    inodes.unlock(child);
    if (!directory || !dotdot.inode_no || dotdot.inode_no == child->inode_no)
        return NULL;

    Inode *parent = inodes.get(dotdot.inode_no);
    inodes.lock(parent);
    bool live = parent->entry.type == INODE_DIRECTORY && parent->entry.num_links;
    inodes.unlock(parent);
    if (!live) {
        inodes.put(NULL, parent);
        return NULL;
    }
    return parent;
}

static bool rename_would_cycle(usize source_no, Inode *destination_parent)
{
    Inode *current = inodes.share(destination_parent);
    for (usize depth = 0; current->inode_no != ROOT_INODE_NO; depth++) {
        if (depth >= 256 || current->inode_no == source_no) {
            inodes.put(NULL, current);
            return true;
        }
        Inode *parent = rename_parent(current);
        inodes.put(NULL, current);
        if (!parent)
            return true;
        current = parent;
    }
    inodes.put(NULL, current);
    return false;
}

static bool rename_dir_empty(Inode *directory)
{
    DirEntry entry;
    for (usize offset = 2 * sizeof(entry); offset < directory->entry.num_bytes;
         offset += sizeof(entry)) {
        if (inodes.read(directory, (u8 *)&entry, offset, sizeof(entry)) !=
            sizeof(entry))
            PANIC();
        if (entry.inode_no)
            return false;
    }
    return true;
}

static void lock_inode_pair(Inode *a, Inode *b)
{
    if (a == b) {
        inodes.lock(a);
    } else if (a->inode_no < b->inode_no) {
        inodes.lock(a);
        inodes.lock(b);
    } else {
        inodes.lock(b);
        inodes.lock(a);
    }
}

static void unlock_inode_pair(Inode *a, Inode *b)
{
    if (a == b) {
        inodes.unlock(a);
    } else if (a->inode_no < b->inode_no) {
        inodes.unlock(b);
        inodes.unlock(a);
    } else {
        inodes.unlock(a);
        inodes.unlock(b);
    }
}

static int rename_entries(OpContext *ctx, Inode *old_parent,
                          const char *old_name, Inode *new_parent,
                          const char *new_name)
{
    inodes.lock(old_parent);
    if (!old_parent->entry.num_links) {
        inodes.unlock(old_parent);
        return -ENOENT;
    }
    usize old_index;
    usize source_no = inodes.lookup(old_parent, old_name, &old_index);
    inodes.unlock(old_parent);
    if (!source_no)
        return -ENOENT;

    Inode *source = inodes.get(source_no);
    inodes.lock(source);
    InodeType source_type = source->entry.type;
    bool source_live = source->entry.num_links != 0;
    inodes.unlock(source);
    if (!source_live) {
        inodes.put(ctx, source);
        return -ENOENT;
    }
    if (source_type == INODE_DIRECTORY &&
        rename_would_cycle(source_no, new_parent)) {
        inodes.put(ctx, source);
        return -EINVAL;
    }

    lock_inode_pair(old_parent, new_parent);
    if (!old_parent->entry.num_links || !new_parent->entry.num_links ||
        inodes.lookup(old_parent, old_name, &old_index) != source_no) {
        unlock_inode_pair(old_parent, new_parent);
        inodes.put(ctx, source);
        return -ENOENT;
    }

    usize new_index;
    usize target_no = inodes.lookup(new_parent, new_name, &new_index);
    if (target_no == source_no) {
        unlock_inode_pair(old_parent, new_parent);
        inodes.put(ctx, source);
        return 0;
    }
    Inode *target = target_no ? inodes.get(target_no) : NULL;
    if (target)
        lock_inode_pair(source, target);
    else
        inodes.lock(source);

    int result = 0;
    bool source_directory = source->entry.type == INODE_DIRECTORY;
    bool target_directory = target && target->entry.type == INODE_DIRECTORY;
    if (source->entry.num_links == 0) {
        result = -ENOENT;
        goto unlock_inodes;
    }
    if (target && !target->entry.num_links) {
        result = -ENOENT;
        goto unlock_inodes;
    }
    if (target && source_directory != target_directory) {
        result = source_directory ? -ENOTDIR : -EISDIR;
        goto unlock_inodes;
    }
    if (target_directory && !rename_dir_empty(target)) {
        result = -ENOTEMPTY;
        goto unlock_inodes;
    }

    DirEntry dotdot;
    if (source_directory && old_parent != new_parent &&
        (inodes.read(source, (u8 *)&dotdot, sizeof(DirEntry), sizeof(dotdot)) !=
             sizeof(dotdot) || dotdot.inode_no != old_parent->inode_no)) {
        result = -EIO;
        goto unlock_inodes;
    }

    if (target || old_parent == new_parent) {
        DirEntry replacement = {0};
        replacement.inode_no = source_no;
        strncpy(replacement.name, new_name, sizeof(replacement.name));
        usize slot = target ? new_index : old_index;
        if (inodes.write(ctx, new_parent, (u8 *)&replacement,
                         slot * sizeof(replacement), sizeof(replacement)) !=
            sizeof(replacement)) {
            result = -ENOSPC;
            goto unlock_inodes;
        }
    } else if (inodes.insert(ctx, new_parent, new_name, source_no) ==
               (usize)-1) {
        result = -ENOSPC;
        goto unlock_inodes;
    }

    if (target || old_parent != new_parent)
        inodes.remove(ctx, old_parent, old_index);
    if (source_directory && old_parent != new_parent) {
        dotdot.inode_no = new_parent->inode_no;
        if (inodes.write(ctx, source, (u8 *)&dotdot, sizeof(DirEntry),
                         sizeof(dotdot)) != sizeof(dotdot))
            PANIC();
    }
    if (source_directory) {
        if (old_parent == new_parent) {
            if (target_directory)
                old_parent->entry.num_links--;
        } else {
            old_parent->entry.num_links--;
            if (!target_directory)
                new_parent->entry.num_links++;
        }
    }
    if (target_directory)
        target->entry.num_links = 0;
    else if (target)
        target->entry.num_links--;

    if (source_directory && old_parent != new_parent) {
        inodes.sync(ctx, old_parent, true);
        inodes.sync(ctx, new_parent, true);
    } else if (source_directory && target_directory) {
        inodes.sync(ctx, old_parent, true);
    }
    if (target)
        inodes.sync(ctx, target, true);

unlock_inodes:
    if (target)
        unlock_inode_pair(source, target);
    else
        inodes.unlock(source);
    unlock_inode_pair(old_parent, new_parent);
    inodes.put(ctx, source);
    if (target)
        inodes.put(ctx, target);
    return result;
}

define_syscall(renameat, int olddirfd, const char *oldpath, int newdirfd,
                const char *newpath)
{
    if (block_device_failed())
        return -EIO;
    char oldkpath[256], newkpath[256];
    int error = copy_rename_path(oldpath, oldkpath, sizeof(oldkpath));
    if (error)
        return error;
    error = copy_rename_path(newpath, newkpath, sizeof(newkpath));
    if (error)
        return error;

    error = validate_rename_dirfd(olddirfd, oldkpath);
    if (error)
        return error;
    error = validate_rename_dirfd(newdirfd, newkpath);
    if (error)
        return error;

    unalertable_acquire_sleeplock(&rename_lock);
    OpContext ctx;
    bcache.begin_op(&ctx);
    Inode *old_base = rename_base(olddirfd, oldkpath);
    if (!old_base && oldkpath[0] != '/' && olddirfd != AT_FDCWD) {
        error = -EBADF;
        goto done;
    }
    char old_name[FILE_NAME_MAX_LENGTH];
    Inode *old_parent = nameiparent_at(old_base, oldkpath, old_name, &ctx);
    if (!old_parent) {
        error = -ENOENT;
        goto done;
    }
    inodes.unlock(old_parent);
    if (!old_name[0]) {
        error = -ENAMETOOLONG;
        goto put_old;
    }
    if (!strncmp(old_name, ".", sizeof(old_name)) ||
        !strncmp(old_name, "..", sizeof(old_name))) {
        error = -EINVAL;
        goto put_old;
    }

    Inode *new_base = rename_base(newdirfd, newkpath);
    if (!new_base && newkpath[0] != '/' && newdirfd != AT_FDCWD) {
        error = -EBADF;
        goto put_old;
    }
    char new_name[FILE_NAME_MAX_LENGTH];
    Inode *new_parent = nameiparent_at(new_base, newkpath, new_name, &ctx);
    if (!new_parent) {
        error = -ENOENT;
        goto put_old;
    }
    inodes.unlock(new_parent);
    if (!new_name[0]) {
        error = -ENAMETOOLONG;
        goto put_both;
    }
    if (!strncmp(new_name, ".", sizeof(new_name)) ||
        !strncmp(new_name, "..", sizeof(new_name))) {
        error = -EINVAL;
        goto put_both;
    }

    error = rename_entries(&ctx, old_parent, old_name, new_parent, new_name);
put_both:
    inodes.put(&ctx, new_parent);
put_old:
    inodes.put(&ctx, old_parent);
done:
    bcache.end_op(&ctx);
    release_sleeplock(&rename_lock);
    if (error == 0 && block_device_failed())
        return -EIO;
    return error;
}
