// SPDX-License-Identifier: GPL-2.0
#include <linux/sizes.h>

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/uaccess.h>
#include <linux/errno.h>
#include <linux/version.h>

#define DEVICE_NAME "sbpipe"
#include <linux/poll.h>
#include <linux/slab.h>
#define DEVICE_COUNT 2
static unsigned int capacity = 4096;
module_param(capacity, uint, 0444);

struct sbpipe_device {
    struct cdev cdev;
    dev_t devt;
    char *ring, *tmp;
    size_t head, tail, count;
    unsigned writers;
    struct mutex lock;
    wait_queue_head_t rq, wq;
};
static struct sbpipe_device devices[DEVICE_COUNT];
static dev_t first_dev;
static struct class *sbclass;

static int sbpipe_open(struct inode *inode, struct file *f)
{
    struct sbpipe_device *d = container_of(inode->i_cdev, struct sbpipe_device, cdev);
    int ret = stream_open(inode, f);
    if (ret)
        return ret;
    f->private_data = d;
    if (f->f_mode & FMODE_WRITE) {
        mutex_lock(&d->lock);
        WRITE_ONCE(d->writers, d->writers + 1);
        mutex_unlock(&d->lock);
    }
    return 0;
}

static int sbpipe_release(struct inode *inode, struct file *f)
{
    struct sbpipe_device *d = f->private_data;
    if (f->f_mode & FMODE_WRITE) {
        mutex_lock(&d->lock);
        WRITE_ONCE(d->writers, d->writers - 1);
        mutex_unlock(&d->lock);
        wake_up_interruptible(&d->rq);
    }
    return 0;
}

static ssize_t sbpipe_read(struct file *f, char __user *buf, size_t len, loff_t *pos)
{
    struct sbpipe_device *d = f->private_data;
    size_t n, first;
    int ret;

    if (!len)
        return 0;
    for (;;) {
        if (mutex_lock_interruptible(&d->lock))
            return -ERESTARTSYS;
        if (d->count)
            break;
        if (!d->writers || (f->f_flags & O_NONBLOCK)) {
            ret = d->writers ? -EAGAIN : 0;
            mutex_unlock(&d->lock);
            return ret;
        }
#ifndef SBPIPE_BUGGY
        mutex_unlock(&d->lock);
#endif
        ret = wait_event_interruptible(d->rq, READ_ONCE(d->count) || !READ_ONCE(d->writers));
#ifdef SBPIPE_BUGGY
        mutex_unlock(&d->lock);
#endif
        if (ret)
            return -ERESTARTSYS;
    }
    n = min(len, d->count);
    first = min(n, capacity - d->tail);
    if (copy_to_user(buf, d->ring + d->tail, first) ||
        (n > first && copy_to_user(buf + first, d->ring, n - first))) {
        mutex_unlock(&d->lock);
        return -EFAULT;
    }
    d->tail = (d->tail + n) % capacity;
    WRITE_ONCE(d->count, d->count - n);
    mutex_unlock(&d->lock);
    wake_up_interruptible(&d->wq);
    return n;
}

static ssize_t sbpipe_write(struct file *f, const char __user *buf, size_t len, loff_t *pos)
{
    struct sbpipe_device *d = f->private_data;
    size_t n, first, need = len <= 64 ? len : 1;

    if (!len)
        return 0;
    for (;;) {
        if (mutex_lock_interruptible(&d->lock))
            return -ERESTARTSYS;
        if (capacity - d->count >= need)
            break;
        mutex_unlock(&d->lock);
        if (f->f_flags & O_NONBLOCK)
            return -EAGAIN;
        if (wait_event_interruptible(d->wq, capacity - READ_ONCE(d->count) >= need))
            return -ERESTARTSYS;
    }
    n = min(len, capacity - d->count);
    if (copy_from_user(d->tmp, buf, n)) {
        mutex_unlock(&d->lock);
        return -EFAULT;
    }
    first = min(n, capacity - d->head);
    memcpy(d->ring + d->head, d->tmp, first);
    memcpy(d->ring, d->tmp + first, n - first);
    d->head = (d->head + n) % capacity;
    WRITE_ONCE(d->count, d->count + n);
    mutex_unlock(&d->lock);
    wake_up_interruptible(&d->rq);
    return n;
}

static __poll_t sbpipe_poll(struct file *f, poll_table *wait)
{
    struct sbpipe_device *d = f->private_data;
    __poll_t mask = 0;
    poll_wait(f, &d->rq, wait);
    poll_wait(f, &d->wq, wait);
    mutex_lock(&d->lock);
    if (d->count && (f->f_mode & FMODE_READ))
        mask |= EPOLLIN | EPOLLRDNORM;
    if (d->count < capacity && (f->f_mode & FMODE_WRITE))
        mask |= EPOLLOUT | EPOLLWRNORM;
    mutex_unlock(&d->lock);
    return mask;
}

static const struct file_operations sbpipe_fops = {
    .owner   = THIS_MODULE,
    .open    = sbpipe_open,
    .release = sbpipe_release,
    .read    = sbpipe_read,
    .write   = sbpipe_write,
    .poll    = sbpipe_poll,
};

static int __init sbpipe_init(void)
{
    struct device *dev;
    int ret;
    int i;

    

    if (capacity < 64 || capacity > SZ_1M)
        return -EINVAL;
    ret = alloc_chrdev_region(
        &first_dev,
        0,
        DEVICE_COUNT,
        DEVICE_NAME
    );

    if (ret < 0)
        return ret;

    

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)

    sbclass = class_create(DEVICE_NAME);

#else

    sbclass = class_create(THIS_MODULE, DEVICE_NAME);

#endif

    if (IS_ERR(sbclass)) {
        ret = PTR_ERR(sbclass);
        goto err_region;
    }

    

    for (i = 0; i < DEVICE_COUNT; i++) {

        

        devices[i].devt = MKDEV(
            MAJOR(first_dev),
            MINOR(first_dev) + i
        );

        

        struct sbpipe_device *d = &devices[i];
        mutex_init(&d->lock);
        init_waitqueue_head(&d->rq);
        init_waitqueue_head(&d->wq);
        d->ring = kvzalloc(2 * capacity, GFP_KERNEL);
        if (!d->ring) {
            ret = -ENOMEM;
            goto err_devices;
        }
        d->tmp = d->ring + capacity;

        

        cdev_init(
            &devices[i].cdev,
            &sbpipe_fops
        );

        devices[i].cdev.owner = THIS_MODULE;

        

        ret = cdev_add(
            &devices[i].cdev,
            devices[i].devt,
            1
        );

        if (ret < 0) {
            kvfree(d->ring);
            goto err_devices;
        }

        

        dev = device_create(
            sbclass,
            NULL,
            devices[i].devt,
            NULL,
            "sbpipe%d",
            i
        );

        if (IS_ERR(dev)) {
            ret = PTR_ERR(dev);
            goto err_current_cdev;
        }

        

        pr_info(
            "sbpipe: registered sbpipe%d "
            "(major=%u, minor=%u)\n",
            i,
            MAJOR(devices[i].devt),
            MINOR(devices[i].devt)
        );
    }

    pr_info(
        "sbpipe: registered %d independent devices\n",
        DEVICE_COUNT
    );

    return 0;

err_current_cdev:

    

    cdev_del(&devices[i].cdev);
        kvfree(devices[i].ring);

err_devices:

    

    while (--i >= 0) {

        device_destroy(
            sbclass,
            devices[i].devt
        );

        cdev_del(&devices[i].cdev);
        kvfree(devices[i].ring);
    }

    class_destroy(sbclass);

err_region:

    unregister_chrdev_region(
        first_dev,
        DEVICE_COUNT
    );

    return ret;
}

static void __exit sbpipe_exit(void)
{
    int i;

    

    for (i = DEVICE_COUNT - 1; i >= 0; i--) {

        device_destroy(
            sbclass,
            devices[i].devt
        );

        cdev_del(&devices[i].cdev);
        kvfree(devices[i].ring);

        pr_info(
            "sbpipe: removed sbpipe%d\n",
            i
        );
    }

    

    class_destroy(sbclass);

    

    unregister_chrdev_region(
        first_dev,
        DEVICE_COUNT
    );

    pr_info(
        "sbpipe: unregistered %d independent devices\n",
        DEVICE_COUNT
    );
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Tran Thi Quyen - 24020627");

MODULE_DESCRIPTION(
    "Modern sbpipe driver - two independent buffers"
);
