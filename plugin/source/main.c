/*
 * pkgi_bgdl: PKGi's VSH plugin.  It runs inside the XMB and adds background
 * downloads to the XMB's download queue for PKGi, through the XMB's own task
 * store (esecron.h), so they show up at once instead of after a reboot.
 * PKGi talks to it through ps3mapi-lib's vshlink (the server side is
 * vshlink_plugin.h); ../../include/pkgi_bgdl.h has the commands.
 *
 * Debug builds (make DEBUG=1, PKGI_BGDL_DEBUG) log every step to
 * /dev_hdd0/tmp/pkgi/bgdl.log, and to /dev_usb000/pkgi_bgdl.log when a USB
 * drive is in; release builds write no log.
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 2 of the License, or (at your option)
 * any later version.
 */
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/moduleexport.h>
#include <vsh/vsh.h>
#include <vsh/plugin.h>
#include "vshlink_plugin.h"
#include "pkgi_bgdl.h"
#include "esecron.h"

SYS_MODULE_INFO(pkgi_bgdl, 0, 2, 0);
SYS_MODULE_START(plugin_start);
SYS_MODULE_STOP(plugin_stop);

/* Where task folders are (the XMB's: changed only for tests). */
#ifndef BGDL_TASK_ROOT
#define BGDL_TASK_ROOT "/dev_hdd0/vsh/task"
#endif

static vsh_plugin_thread worker;
static vshlink_server_t server;
static char buffer[PKGI_BGDL_TEXT_MAX];
static u8 request[PKGI_BGDL_REQUEST_MAX];

#ifdef PKGI_BGDL_DEBUG
static const char *log_paths[] = { "/dev_hdd0/tmp/pkgi/bgdl.log", "/dev_usb000/pkgi_bgdl.log" };

static void log_line(const char *line)
{
	unsigned i;
	u64 written;

	for (i = 0; i < sizeof(log_paths) / sizeof(log_paths[0]); i++) {
		s32 fd;

		if (sysLv2FsOpen(log_paths[i], SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND, &fd, 0666, NULL, 0) != 0)
			continue;
		sysLv2FsWrite(fd, line, strlen(line), &written);
		sysLv2FsFsync(fd);
		sysLv2FsClose(fd);
	}
}

#define LOG(...) do { char l_[PKGI_BGDL_TEXT_MAX + 96]; snprintf(l_, sizeof(l_), __VA_ARGS__); log_line(l_); } while (0)
#else
/* No log: the arguments are still checked (and count as used), then dropped */
#define LOG(...) do { if (0) snprintf(NULL, 0, __VA_ARGS__); } while (0)
#endif

static u32 be32(const u8 *p)
{
	return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

/* ------------------------------------------------------------------------- */

static int read_file(const char *path, u8 *buf, u32 max, u32 *len)
{
	s32 fd;
	u64 got = 0;
	sysFSStat st;

	if (sysLv2FsStat(path, &st) != 0 || st.st_size > max)
		return 0;
	if (sysLv2FsOpen(path, SYS_O_RDONLY, &fd, 0, NULL, 0) != 0)
		return 0;
	sysLv2FsRead(fd, buf, st.st_size, &got);
	sysLv2FsClose(fd);
	*len = (u32)got;
	return got == st.st_size;
}

/* Copy the icon into the task folder (PKGi deletes its own copy). */
static int copy_file(const char *from, const char *to)
{
	s32 in, out;
	u64 got, put;
	static u8 buf[0x4000];
	int ok = 1;

	if (sysLv2FsOpen(from, SYS_O_RDONLY, &in, 0, NULL, 0) != 0)
		return 0;
	if (sysLv2FsOpen(to, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &out, 0666, NULL, 0) != 0) {
		sysLv2FsClose(in);
		return 0;
	}
	while (ok && sysLv2FsRead(in, buf, sizeof(buf), &got) == 0 && got > 0)
		ok = sysLv2FsWrite(out, buf, got, &put) == 0 && put == got;
	sysLv2FsClose(in);
	sysLv2FsClose(out);
	return ok;
}

static int is_xmb_tag(u32 tag)
{
	switch (tag) {
	case ESECRON_TAG_KIND: case ESECRON_TAG_SEQ: case ESECRON_TAG_66: case ESECRON_TAG_STATE:
	case ESECRON_TAG_6C: case ESECRON_TAG_F8: case ESECRON_TAG_F9:
		return 1;
	}
	return 0;
}

static int is_part_key(u32 tag)
{
	return tag >= ESECRON_TAG_PART_BASE && tag < ESECRON_TAG_PART_BASE + 0x20 * 64 &&
	       (tag - ESECRON_TAG_PART_BASE) % 0x20 == 0xe;
}

/* Check a request: u32 0, then (tag, size, size, data) entries. */
static int request_valid(const u8 *req, u32 len)
{
	u32 o = 4;

	if (len < 4 || be32(req) != 0)
		return 0;
	while (o < len) {
		u32 size;

		if (len - o < 12)
			return 0;
		size = be32(req + o + 4);
		if (size != be32(req + o + 8) || size > len - o - 12)
			return 0;
		o += 12 + size;
	}
	return 1;
}

static u64 be64(const u8 *p)
{
	return ((u64)be32(p) << 32) | be32(p + 4);
}

/* The Store creates the package file at its full size before the download
   starts; so did PKGi's task files.  Same 8 bytes as PKGi wrote, then extend. */
static int create_placeholder(const char *file, u64 size)
{
	s32 fd;
	u64 put;

	if (sysLv2FsOpen(file, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &fd, 0666, NULL, 0) != 0)
		return 0;
	sysLv2FsWrite(fd, "PKGi PS3", 8, &put);
	sysLv2FsClose(fd);
	return put == 8 && sysLv2FsTruncate(file, size) == 0;
}

/* Create a download task from the request file at path; returns 0 or an error. */
static s32 queue(const char *path, u32 *task)
{
	u32 db, id = 0, len, o, tags = 0;
	esecron_obj obj;
	u8 f9[32];
	char folder[96], icon[112], pkg[256] = "";
	u64 size_ce = 0, size_fa = 0, pkg_size;
	int have_icon = 0;
	s32 res;

	if (!read_file(path, request, sizeof(request), &len) || !request_valid(request, len)) {
		LOG("queue %s: bad request file\n", path);
		return PKGI_BGDL_ERR_REQUEST;
	}

	db = esecron_db();
	res = esecron_create_task(db, &id, ESECRON_KIND_DOWNLOAD);
	LOG("create task -> 0x%08x, id 0x%08x\n", (unsigned)res, (unsigned)id);
	if (res != 0)
		return res;
	snprintf(folder, sizeof(folder), BGDL_TASK_ROOT "/%08x", (unsigned)id);
	snprintf(icon, sizeof(icon), "%s/ICON_FILE", folder);

	/* First, without holding the task store's lock: the package file name,
	   the sizes, and the icon (copied into the task folder). */
	for (o = 4; o < len; ) {
		u32 tag = be32(request + o), size = be32(request + o + 4);
		const u8 *data = request + o + 12;

		o += 12 + size;
		if (tag == ESECRON_TAG_FILENAME && size > 1 && size < sizeof(pkg) - strlen(folder) - 1 &&
		    data[size - 1] == 0 && !memchr(data, '/', size))
			snprintf(pkg, sizeof(pkg), "%s/%s", folder, (const char *)data);
		else if (tag == ESECRON_TAG_SIZE && size == 8)
			size_ce = be64(data);
		else if (tag == ESECRON_TAG_TOTAL_SIZE && size == 8)
			size_fa = be64(data);
		else if (tag == ESECRON_TAG_ICON && size > 1 && size <= PKGI_BGDL_TEXT_MAX && data[size - 1] == 0) {
			have_icon = copy_file((const char *)data, icon);
			if (!have_icon)
				LOG("icon %s: not copied\n", (const char *)data);
		}
	}

	/* The task's own 32-byte key, repeated in each part's +0xe tag.  A
	   reader holds the store's read lock from open to close. */
	memset(f9, 0, sizeof(f9));
	esecron_reader_open(&obj, id);
	res = esecron_reader_status(&obj);
	if (res == 0)
		res = esecron_reader_get(&obj, ESECRON_TAG_F9, f9, sizeof(f9));
	esecron_reader_close(&obj);
	LOG("read 0xf9 -> 0x%08x\n", (unsigned)res);

	/* The tags.  A writer holds the store's write lock from open to close
	   (the XMB's own download thread waits meanwhile): only writes here. */
	esecron_writer_open(&obj, id);
	res = esecron_writer_status(&obj);
	for (o = 4; res == 0 && o < len; ) {
		u32 tag = be32(request + o), size = be32(request + o + 4);
		const u8 *data = request + o + 12;

		o += 12 + size;
		if (is_xmb_tag(tag))
			continue;
		if (tag == ESECRON_TAG_ICON) {
			if (!have_icon)
				continue;
			data = (const u8 *)icon;
			size = strlen(icon) + 1;
		} else if (is_part_key(tag) && size == sizeof(f9)) {
			data = f9;
		}
		res = esecron_writer_set(&obj, tag, data, size);
		if (res != 0)
			LOG("set tag 0x%x (%u bytes) -> 0x%08x\n", (unsigned)tag, (unsigned)size, (unsigned)res);
		tags++;
	}
	if (res == 0)
		res = esecron_writer_commit(&obj);
	esecron_writer_close(&obj);
	LOG("wrote %u tags -> 0x%08x\n", (unsigned)tags, (unsigned)res);

	/* The package file, at its full size (all parts), before the start. */
	pkg_size = size_fa ? size_fa : size_ce;
	if (res == 0) {
		if (!pkg[0] || !pkg_size || !create_placeholder(pkg, pkg_size))
			res = PKGI_BGDL_ERR_PLACEHOLDER;
		LOG("package file %s, %llu bytes -> 0x%08x\n", pkg[0] ? pkg : "(no name)", (unsigned long long)pkg_size,
		    (unsigned)res);
	}

	if (res == 0) {
		res = esecron_start_task(db, id);
		LOG("start task 0x%08x -> 0x%08x\n", (unsigned)id, (unsigned)res);
	}
	if (res != 0) {
		s32 del = esecron_delete_task(db, id);

		LOG("delete task 0x%08x -> 0x%08x\n", (unsigned)id, (unsigned)del);
		if (pkg[0])
			sysLv2FsUnlink(pkg);
		return res;
	}
	sysLv2FsUnlink(path);
	*task = id;
	return 0;
}

/* ------------------------------------------------------------------------- */

/* NOTIFY: show it, and log it. */
static int32_t notify(const char *text)
{
	int32_t res = vshlink_notify_vshtask(text);

	LOG("notify \"%s\" -> %d\n", text, (int)res);
	return res;
}

static int handle(vshlink_server_t *s, const vshlink_cmd_t *cmd, vshlink_reply_t *reply)
{
	u32 id = 0;

	switch (cmd->op) {
	case PKGI_BGDL_OP_QUEUE:
		if (cmd->len == 0 || cmd->truncated) {
			LOG("queue: no request path\n");
			reply->result = PKGI_BGDL_ERR_REQUEST;
			return 1;
		}
		reply->result = queue(cmd->data, &id);
		reply->value = id;
		LOG("queue %s -> 0x%08x, task 0x%08x\n", cmd->data, (unsigned)reply->result, (unsigned)id);
		return 1;
	}
	LOG("unknown command 0x%02x\n", cmd->op);
	return VSHLINK_UNHANDLED;
}

static void run(vsh_plugin_thread *t)
{
	s32 res;

	res = vshlink_server_open(&server, PKGI_BGDL_KEY, PKGI_BGDL_VERSION, buffer, sizeof(buffer), handle, NULL);
	LOG("pkgi_bgdl plugin %d: command queue -> 0x%08x\n", PKGI_BGDL_VERSION, (unsigned)res);
	if (res != 0)
		return;
	server.notify = notify;

	/* Take commands, looking at the stop flag at least every 200 ms. */
	while (!vshPluginShouldStop(t))
		vshlink_server_poll(&server, 200 * 1000);

	vshlink_server_close(&server);
	LOG("stopped\n");
}

int plugin_start(size_t args, void *argp)
{
	vshPluginThreadStart(&worker, run, 1000, 0x8000, "pkgi_bgdl");
	return SYS_PRX_RESIDENT;
}

int plugin_stop(size_t args, void *argp)
{
	vshPluginThreadStop(&worker);
	return SYS_PRX_STOP_OK;
}
