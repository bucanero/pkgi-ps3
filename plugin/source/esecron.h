/*
 * The XMB's background-download task store (vsh.self's "esecron" exports);
 * the stubs are in ../esecron (esecron.nids says where each comes from).
 *
 * Tasks are folders /dev_hdd0/vsh/task/<id as %08x> holding d0.pdb/d1.pdb (two
 * copies of the task's tags).  Readers and writers are small objects on the
 * caller's stack (12 bytes in the firmware's own callers); these use more.
 *
 * Locking (per Mysis' analysis of these exports,
 * https://psx-place.com/threads/background-download-feature-thread.28433/):
 * reader_open takes the store's global read lock and writer_open
 * its write lock; the matching close releases it, so call close after every
 * open, whatever status said.  While a writer is open the XMB's own download
 * thread waits: do only the tag writes between open and close.
 */
#ifndef ESECRON_H
#define ESECRON_H

#include <ppu-types.h>

typedef struct { u32 w[16]; } esecron_obj;

u32 esecron_db(void);
s32 esecron_create_task(u32 db, u32 *id, u32 kind);
s32 esecron_start_task(u32 db, u32 id);
s32 esecron_delete_task(u32 db, u32 id);

void esecron_writer_open(esecron_obj *w, u32 id);
s32 esecron_writer_status(esecron_obj *w);
s32 esecron_writer_set(esecron_obj *w, u32 tag, const void *data, u32 size);
s32 esecron_writer_commit(esecron_obj *w);
void esecron_writer_close(esecron_obj *w);

void esecron_reader_open(esecron_obj *r, u32 id);
s32 esecron_reader_status(esecron_obj *r);
s32 esecron_reader_get(esecron_obj *r, u32 tag, void *buf, u32 size);
void esecron_reader_close(esecron_obj *r);

#define ESECRON_KIND_DOWNLOAD 0

/* Tags the XMB writes itself (create_task) */
#define ESECRON_TAG_KIND       0x64
#define ESECRON_TAG_SEQ        0x65
#define ESECRON_TAG_66         0x66
#define ESECRON_TAG_STATE      0x68
#define ESECRON_TAG_6C         0x6c
#define ESECRON_TAG_F8         0xf8
#define ESECRON_TAG_F9         0xf9   /* 32 bytes */

/* Tags a downloader writes (see the Store's tasks) */
#define ESECRON_TAG_ICON       0x6a
#define ESECRON_TAG_FILENAME   0xcb   /* package file name, in the task folder */
#define ESECRON_TAG_SIZE       0xce   /* u64: size (single file; part 0 when in parts) */
#define ESECRON_TAG_TOTAL_SIZE 0xfa   /* u64: total size, packages in parts */
#define ESECRON_TAG_PART_BASE  0x1380 /* + 0x20 * part: +8 url, +9 name, +a size, +d, +e = f9 */

#endif
