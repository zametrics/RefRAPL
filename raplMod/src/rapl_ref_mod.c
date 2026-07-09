#include <linux/version.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/uaccess.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>

#include <linux/mm.h>
#include <asm/msr.h>
#include <linux/types.h>

//hr timer stuff
#include <linux/hrtimer.h>
#include <linux/ktime.h>


// Used for sysfs and kobject creation
#include <linux/sysfs.h>
#include <linux/kobject.h>
#include <linux/string.h>

/*
    Kernel Mod that sends the 2000 most recent rapl values to a proc file
    based on the tutorial here https://medium.com/dvt-engineering/how-to-write-your-first-linux-kernel-module-cf284408beeb
    see timer docs https://www.kernel.org/doc/html/next/timers/delay_sleep_functions.html
*/

//timer wait def
#define MS_TO_WAIT 1
//size of output arr
#define MEAS_NUM 128 //can be made config if needed
#define MEAS_MASK MEAS_NUM - 1
//buffer witten to the proc system
#define OUT_BUFF_SIZE 87 * (MEAS_NUM + 1)



struct raplMeasurement
{
    u64 ms_timestamp;
    u64 pkg, pp0, pp1, dram;
};

// arr of measuments
struct raplMeasurement measurements[MEAS_NUM];
#define MES_SIZE sizeof(measurements)

// index of next measument to write to
int mindex = 0;

// allocted here to avoid repated allocations on stack frames
// char out_buff[OUT_BUFF_SIZE];

// Module metadata
MODULE_AUTHOR("Jeremy G Diamond");
MODULE_DESCRIPTION("rapl_ref_mod");
MODULE_LICENSE("GPL");

// allocted here to avoid repated allocations on stack frames
char out_buff[OUT_BUFF_SIZE];
static size_t cached_len;

static struct proc_dir_entry* proc_entry;
static struct kobject *rapl_ref_kobj; // sys/kernel/rapl_ref folder object

static ssize_t custom_read(struct file* file, char __user* user_buffer, size_t count, loff_t* offset)
{
    printk(KERN_INFO "printing meas");
    // header line: len = 24
    // "ts, pkg, pp0, pp1, dram\n"
    // example line: len = 87: using hex to save space
    // char *ex = "0xffffffff,0xffffffffffffffff,0xffffffffffffffff,0xffffffffffffffff,0xffffffffffffffff\n"  

    snprintf(out_buff, 25, "ts, pkg, pp0, pp1, dram\n");
    int place = 24;

    for(int i = 0; i < MEAS_NUM; ++i){
        place += snprintf(out_buff + place, 87, "%llx,%llx,%llx,%llx,%llx\n", measurements[i].ms_timestamp,measurements[i].pkg,measurements[i].pp0,measurements[i].pp1,measurements[i].dram);
    }
    int mess_length = strlen(out_buff); 
    if (*offset > 0)
        return 0; 

    long cpRes = copy_to_user(user_buffer, out_buff, mess_length);
    if(cpRes != 0){
        printk(KERN_INFO "print of meas failed");
    }
    *offset = mess_length; 
    return mess_length;
}

/*
 * This function is called by sysfs when userspace reads:
 *
 *     /sys/kernel/rapl_ref/rapl_ref
 *
 * Example userspace command:
 *
 *     cat /sys/kernel/rapl_ref/rapl_ref
 *
 * The job of this function is:
 *
 * 1. Convert the binary measurement array "measurements[]" into readable text.
 * 2. Store that text in the global buffer "out_buff".
 * 3. Copy the requested part of "out_buff" into the sysfs buffer "buf".
 *
 * Because sysfs may read large files in multiple chunks, this function receives:
 *
 *     off   = where this read starts inside the file
 *     count = maximum number of bytes sysfs wants this time
 *
 * The function must return the number of bytes copied.
 * Returning 0 means "end of file".
 */
static ssize_t rapl_ref_bin_read(struct file *filp,
                                 struct kobject *kobj,
                                 const struct bin_attribute *attr,
                                 char *buf,
                                 loff_t off,
                                 size_t count)
{
    /*
     * "place" tracks the current write position inside "out_buff".
     *
     * Example:
     *
     *     place = 0
     *
     * means the next text should be written at the beginning of "out_buff".
     *
     * After writing the header, "place" moves forward.
     * After each measurement row, "place" moves forward again.
     */
    int place = 0;

    /*
     * This will later store how many bytes we should copy into "buf"
     * for this particular read call.
     *
     * We cannot always copy the whole file, because sysfs may only ask
     * for a limited number of bytes in "count" - 4kb max? 
     */
    size_t bytes_to_copy;

    /*
     * "off" is the read offset.
     *
     * off == 0 means userspace is starting to read the file from the beginning.
     *
     * We only rebuild the text output when off == 0.
     *
     * Why?
     *
     * Because sysfs may read the file in chunks:
     *
     *     first call:  off = 0
     *     second call: off = 4096
     *     third call:  off = 8192
     *
     * If we rebuilt "out_buff" on every call, the timer could update
     * "measurements[]" between chunks. Then userspace might receive a mixed
     * output: first chunk from old measurements, second chunk from new ones.
     *
     * So we build one text snapshot at off == 0, then reuse it for later chunks.
     */
    if (off == 0) {

        printk(KERN_INFO "printing sysfs meas");

        /*
         * Write the CSV header line into "out_buff".
         *
         * "out_buff + place" means:
         *
         *     start writing at position "place" inside "out_buff"
         *
         * Since place is 0 here, this writes at the beginning.
         *
         * "OUT_BUFF_SIZE - place" means:
         *
         *     how much free space is still available in "out_buff"
         *
         * "scnprintf()" writes formatted text safely and returns how many
         * characters it actually wrote.
         *
         * "place += ..." moves "place" forward so the next write appends
         * after the header instead of overwriting it.
         */
        place += scnprintf(out_buff + place, OUT_BUFF_SIZE - place,
                           "ts, pkg, pp0, pp1, dram\n");

        /*
         * Write one text row for each stored measurement.
         *
         * MEAS_NUM is 128, so this loop prints:
         *
         *     measurements[0]
         *     measurements[1]
         *     ...
         *     measurements[127]
         */
        for (int i = 0; i < MEAS_NUM; ++i) {
            /*
             * Append one measurement row to "out_buff".
             *
             * Format:

             *     timestamp,pkg,pp0,pp1,dram
             *
             * "%llx" prints a value in hexadecimal.

             *
             */
            place += scnprintf(out_buff + place, OUT_BUFF_SIZE - place,
                               "%llx,%llx,%llx,%llx,%llx\n",
                               measurements[i].ms_timestamp,
                               measurements[i].pkg,
                               measurements[i].pp0,
                               measurements[i].pp1,
                               measurements[i].dram);
        }

        /*
         * After writing the header and all measurement rows, "place" now equals
         * the number of valid bytes inside "out_buff".
         *
         * "out_buff" may be larger than the actual text.
         *
         * Example:
         *
         *     OUT_BUFF_SIZE = 11223
         *     actual text   = 2072 bytes
         *
         * So we store the real text length in "cached_len".
         *
         * Later read calls use "cached_len" to know where the output ends.
         */
        cached_len = place;
    }

    /*
     * If userspace asks to read starting at or after the end of the text,
     * return 0.
     *
     * In a Linux read function, returning 0 means:
     *
     *     end of file
     *
     * This tells programs like "cat" that there is nothing more to read.
     */
    if (off >= cached_len)
        return 0;

    /*
     * Calculate how many bytes remain from the requested offset to the end
     * of the cached output.
     *
     * Example:
     *
     *     cached_len = 2072
     *     off        = 1000
     *
     * Then:
     *
     *     bytes_to_copy = 1072
     */ 
    bytes_to_copy = cached_len - off;

    /*
     * Do not copy more bytes than sysfs requested.
     *
     * "count" is the maximum number of bytes sysfs wants in this call.
     *
     * So the final amount copied should be the smaller of:
     *
     *     bytes left in the file
     *     bytes requested by sysfs
     */
    if (bytes_to_copy > count)
        bytes_to_copy = count;

    /*
     * Copy the requested chunk of text into the sysfs-provided buffer.
     *
     * Source:
     *
     *     out_buff + off
     *
     * means:
     *
     *     start copying from byte "off" inside "out_buff"
     *
     * Destination:
     *
     *     buf
     *
     * This is a kernel buffer provided by sysfs.
     *
     * Because "buf" is already a kernel buffer, we use "memcpy()".
     * We do not need "copy_to_user()" here.
     */
    memcpy(buf, out_buff + off, bytes_to_copy);

    /*
     * Tell sysfs how many bytes we copied.
     *
     * Sysfs then passes those bytes back to userspace.
     */
    return bytes_to_copy;
}

/*
 * This struct describes the sysfs file we want to create.
 *
 * It does not create the file by itself.
 *
 * Later, this is passed to:
 *
 *     sysfs_create_bin_file(rapl_ref_kobj, &rapl_ref_bin_attr);
 *
 * That call actually creates:
 *
 *     /sys/kernel/rapl_ref/rapl_ref
 */
static struct bin_attribute rapl_ref_bin_attr = {
    /*
     * ".attr" contains the normal sysfs attribute information:
     *
     *     name
     *     permissions
     */
    .attr = {
        /*
         * The filename inside the sysfs folder.
         *
         * Folder:
         *
         *     /sys/kernel/rapl_ref
         *
         * File name:
         *
         *     rapl_ref
         *
         * Full path:
         *
         *     /sys/kernel/rapl_ref/rapl_ref
         */
        .name = "rapl_ref",

        /*
         * File permissions.
         *
         * 0444 means read-only for everyone:
         *
         *     owner: read
         *     group: read
         *     other: read
         *
         * In "ls -l", this looks like:
         *
         *     -r--r--r--
         *
         * So users can do:
         *
         *     cat /sys/kernel/rapl_ref/rapl_ref
         *
         * but they cannot write to the file.
         */
        .mode = 0444,
    },

    /*
     * Maximum possible size of this sysfs binary attribute.
     *
     * OUT_BUFF_SIZE is large enough to hold:
     *
     *     one header line
     *     MEAS_NUM measurement lines
     *
     * The actual current length is stored separately in "cached_len".
     */
    .size = OUT_BUFF_SIZE,

    /*
     * Read callback.
     *
     * This tells sysfs:
     *
     *     when userspace reads this file,
     *     call rapl_ref_bin_read()
     *
     * This is a function pointer.
     * We are not calling the function here.
     * We are giving the kernel the function to call later.
     */
    .read = rapl_ref_bin_read,
};


static struct proc_ops pops = {
    .proc_read = custom_read
};

static struct proc_dir_entry* proc_entry1;
static ssize_t custom_read1(struct file* file, char __user* user_buffer, size_t count, loff_t* offset)
{
    printk(KERN_INFO "bin dump meas");

    long cpRes = copy_to_user(user_buffer, measurements, MES_SIZE);
    if(cpRes != 0){
        printk(KERN_INFO "dump of meas failed");
    }
    *offset = MES_SIZE; 
    return MES_SIZE;
}

static struct proc_ops pops1 = {
    .proc_read = custom_read1
};

//hr timer
static struct hrtimer sampler;
static ktime_t interval;
u8 errorpkg, errorpp0, errorpp1, errordram;

enum hrtimer_restart timer_callback(struct hrtimer *timer)
{
    
    measurements[mindex].ms_timestamp = ktime_to_ms(ktime_get());
    // hardcoded reg numbers for readability, see linux/arc/x86/kernel/msr.c for how to lookup
    // uses rdmsrl_safe instead of rdmsrl_safe_on_cpu assuming single cpu system
    // errorpkg = rdmsrl_safe(0x611, &measurements[mindex].pkg);
    // errorpp0 = rdmsrl_safe(0x639, &measurements[mindex].pp0);
    // errorpp1 = rdmsrl_safe(0x641, &measurements[mindex].pp1);
    // errordram = rdmsrl_safe(0x619, &measurements[mindex].dram);

    //trying direct asm macors
    measurements[mindex].pkg = native_read_msr(0x611);
    measurements[mindex].pp0 = native_read_msr(0x639);
    measurements[mindex].pp1 = native_read_msr(0x641);

    // DRAM (0x619) read disabled: no real DRAM domain on this CPU (i5-13500H);
    // raw native_read_msr on a not-present MSR is undocumented and can fault the CPU.
    measurements[mindex].dram = 0;

    // send message to dmseg every ms when debugging: TODO ifdef this
    // printk(KERN_INFO "timer fire: %lu pkg: %llu, %i pp0: %llu, %i pp1: %llu, %i dram: %llu, %i", 
    // measurements[mindex].ms_timestamp, measurements[mindex].pkg, measurements[mindex].errorpkg, 
    // measurements[mindex].pp0, measurements[mindex].errorpp0, measurements[mindex].pp1, 
    // measurements[mindex].errorpp1, measurements[mindex].dram, measurements[mindex].errordram);
    
    // use bitwise and to mask all bits above array size
    mindex = (mindex + 1) & (MEAS_MASK);

    hrtimer_forward_now(timer, interval);
    return HRTIMER_RESTART;  // or HRTIMER_NORESTART
}


// Custom init and exit methods
static int __init custom_init(void) {
    int err;

    //proc_entry = proc_create("rapl_ref", 0666, NULL, &pops);
    proc_entry1 = proc_create("rapl_ref_dump", 0666, NULL, &pops1);

    rapl_ref_kobj = kobject_create_and_add("rapl_ref", kernel_kobj);
    if (!rapl_ref_kobj) {
        printk(KERN_INFO "failed to create rapl_ref sysfs kobject\n");
        // proc_remove(proc_entry);
        proc_remove(proc_entry1);
        return -ENOMEM;
    }

    err = sysfs_create_bin_file(rapl_ref_kobj, &rapl_ref_bin_attr);
    if (err) {
        printk(KERN_INFO "failed to create rapl_ref sysfs file\n");
        kobject_put(rapl_ref_kobj);
        // proc_remove(proc_entry);
        proc_remove(proc_entry1);
        return err;
    }

    interval = ktime_set(0, 1e6); // 1ms = 1,000,000 ns

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
    hrtimer_setup(&sampler, timer_callback, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
#else
    hrtimer_init(&sampler, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
    sampler.function = timer_callback;
#endif
    hrtimer_start(&sampler, interval, HRTIMER_MODE_REL);
    
    printk(KERN_INFO "rapl_ref_mod loaded.");
    return 0;
}

static void __exit custom_exit(void) {
    printk(KERN_INFO "rapl_ref_mod exit");
    
    sysfs_remove_bin_file(rapl_ref_kobj, &rapl_ref_bin_attr);
    kobject_put(rapl_ref_kobj);

    // proc_remove(proc_entry);
    proc_remove(proc_entry1);
    
    hrtimer_cancel(&sampler);
    // del_timer(&sampler);
}

module_init(custom_init);

module_exit(custom_exit);
