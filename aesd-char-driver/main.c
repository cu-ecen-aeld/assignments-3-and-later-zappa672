/**
 * @file aesdchar.c
 * @brief Functions and data related to the AESD char driver implementation
 *
 * Based on the implementation of the "scull" device driver, found in
 * Linux Device Drivers example code.
 *
 * @author Dan Walkes
 * @date 2019-10-22
 * @copyright Copyright (c) 2019
 *
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/printk.h>
#include <linux/types.h>
#include <linux/cdev.h>
#include <linux/fs.h> // file_operations

#include "aesdchar.h"


int aesd_major =   0; // use dynamic major
int aesd_minor =   0;

MODULE_AUTHOR("zappa672");
MODULE_LICENSE("Dual BSD/GPL");

struct aesd_dev aesd_device;


int aesd_open(struct inode *inode, struct file *filp);
int aesd_release(struct inode *inode, struct file *filp);
ssize_t aesd_read(struct file *filp, char __user *buf, size_t count, loff_t *f_pos);
ssize_t aesd_write(struct file *filp, const char __user *buf, size_t count, loff_t *f_pos);


int aesd_open(struct inode *inode, struct file *filp)
{
    PDEBUG("open");

    struct aesd_dev *dev;

    dev = container_of(inode->i_cdev, struct aesd_dev, cdev);
    filp->private_data = dev;

    return 0;
}

int aesd_release(struct inode *inode, struct file *filp)
{
    PDEBUG("release");
    return 0;
}

ssize_t aesd_read(struct file *filp, char __user *buf, size_t count,
                loff_t *f_pos)
{
    PDEBUG("read %zu bytes with offset %lld", count, *f_pos);

    ssize_t retval = 0;
    size_t entry_count, index;
    struct aesd_buffer_entry* entry;
    struct aesd_dev *dev = filp->private_data;

    if (*f_pos) {
        return 0;
    }

    mutex_lock(dev->lock);

    char* kern_buf = kmalloc(count, GFP_KERNEL);
    if (!kern_buf) {
        PDEBUG("Failed to allocate kernel buffer");
        mutex_unlock(dev->lock);
        return -ENOMEM;
    }

    memset(kern_buf, 0, count);

    if (!dev->buf->full) {
        entry_count = (AESDCHAR_MAX_WRITE_OPERATIONS_SUPPORTED + dev->buf->in_offs - dev->buf->out_offs) % AESDCHAR_MAX_WRITE_OPERATIONS_SUPPORTED;
    } else {
        entry_count = AESDCHAR_MAX_WRITE_OPERATIONS_SUPPORTED;
    }

    retval = 0;

    for (size_t i = 0; i < entry_count; i += 1) {
        index = (dev->buf->out_offs + i) % AESDCHAR_MAX_WRITE_OPERATIONS_SUPPORTED;
        entry = &dev->buf->entry[index];

        PDEBUG("Reading entry %zu: %s (%zu bytes)", index, entry->buffptr, entry->size);

        if (retval + entry->size > count) {
            memcpy(kern_buf+retval, entry->buffptr, count - retval);
            retval = count;
            break;
        } else {
            memcpy(kern_buf+retval, entry->buffptr, entry->size);
            retval += entry->size;
        }
    }

    PDEBUG("Kernel buffer: %s (%zu bytes)", kern_buf, retval);

    if (copy_to_user(buf, kern_buf, count)) {
        retval = -EFAULT;
    }

    if (retval > 0) {
        *f_pos += retval;
    }

    kfree(kern_buf);
    mutex_unlock(dev->lock);
    return retval;
}

ssize_t aesd_write(struct file *filp, const char __user *buf, size_t count,
                loff_t *f_pos)
{
    PDEBUG("write %zu bytes with offset %lld", count, *f_pos);

    struct aesd_dev *dev = filp->private_data;
    struct aesd_buffer_entry* entry;

    mutex_lock(dev->lock);

    if (copy_from_user(dev->write_buf + dev->write_buf_sz, buf, count)) {
        kfree(entry->buffptr);
        kfree(entry);
        mutex_unlock(dev->lock);
        return -EFAULT;
    }

    dev->write_buf_sz += count;

    if (dev->write_buf[dev->write_buf_sz - 1] != '\n') {
        mutex_unlock(dev->lock);
        return count;
    }

    entry = kmalloc(sizeof(struct aesd_buffer_entry), GFP_KERNEL);
    if (!entry) {
        mutex_unlock(dev->lock);
        return -ENOMEM;
    }

    entry->buffptr = kmalloc(dev->write_buf_sz, GFP_KERNEL);
    entry->size = dev->write_buf_sz;

    if (!entry->buffptr) {
        kfree(entry);
        mutex_unlock(dev->lock);
        return -ENOMEM;
    }

    memcpy((char *)entry->buffptr, dev->write_buf, dev->write_buf_sz);
    dev->write_buf_sz = 0;

    if (dev->buf->full) {
        struct aesd_buffer_entry* old_entry = &dev->buf->entry[dev->buf->out_offs];
        kfree((void*)old_entry->buffptr);
    }

    PDEBUG("Adding entry to circular buffer: %s (%zu bytes)", entry->buffptr, entry->size);

    aesd_circular_buffer_add_entry(dev->buf, entry);

    PDEBUG("Buf in_offs, out_offs: %d, %d", dev->buf->in_offs, dev->buf->out_offs);
    
    mutex_unlock(dev->lock);
    return count;
}

struct file_operations aesd_fops = {
    .owner =    THIS_MODULE,
    .read =     aesd_read,
    .write =    aesd_write,
    .open =     aesd_open,
    .release =  aesd_release,
};


static int aesd_setup_cdev(struct aesd_dev *dev)
{
    int err, devno = MKDEV(aesd_major, aesd_minor);

    cdev_init(&dev->cdev, &aesd_fops);
    dev->cdev.owner = THIS_MODULE;
    dev->cdev.ops = &aesd_fops;
    err = cdev_add (&dev->cdev, devno, 1);
    if (err) {
        printk(KERN_ERR "Error %d adding aesd cdev", err);
    }
    return err;
}


int aesd_init_module(void);
void aesd_cleanup_module(void);

int aesd_init_module(void)
{
    dev_t dev = 0;
    int result;
    result = alloc_chrdev_region(&dev, aesd_minor, 1,
            "aesdchar");
    aesd_major = MAJOR(dev);
    if (result < 0) {
        printk(KERN_WARNING "Can't get major %d\n", aesd_major);
        return result;
    }
    memset(&aesd_device,0,sizeof(struct aesd_dev));

    aesd_device.buf = kmalloc(sizeof(struct aesd_circular_buffer), GFP_KERNEL);
    if (!aesd_device.buf) {
        aesd_cleanup_module();
        return -ENOMEM;
    }
    aesd_circular_buffer_init(aesd_device.buf);

    aesd_device.lock = kmalloc(sizeof(struct mutex), GFP_KERNEL);
    if (!aesd_device.lock) {
        aesd_cleanup_module();
        return -ENOMEM;
    }
    mutex_init(aesd_device.lock);

    aesd_device.write_buf = kmalloc(MAX_WRITE_OP_LENGTH, GFP_KERNEL);
    if (!aesd_device.write_buf) {
        aesd_cleanup_module();
        return -ENOMEM;
    }

    result = aesd_setup_cdev(&aesd_device);

    if( result ) {
        aesd_cleanup_module();
    }
    return result;
}

void aesd_cleanup_module(void)
{
    dev_t devno = MKDEV(aesd_major, aesd_minor);

    cdev_del(&aesd_device.cdev);

    if (aesd_device.lock) {
        mutex_destroy(aesd_device.lock);
        kfree(aesd_device.lock);
    }

    if (aesd_device.buf) {
        kfree(aesd_device.buf);
    }

    if (aesd_device.write_buf) {
        kfree(aesd_device.write_buf);
    }

    unregister_chrdev_region(devno, 1);
}


module_init(aesd_init_module);
module_exit(aesd_cleanup_module);
