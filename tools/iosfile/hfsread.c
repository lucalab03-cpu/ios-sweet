/*
 * Files out of iOS's volume (journaled HFS+) into a tar, from Android: the kernel's log and the crash reports of the boot before. Included by
 * iosfile.c. "get" only reads; "drop" writes a package into one file's blocks and "poke" single words into a file's. What the journal holds and is not in its place yet is taken from there, as the kernel's replay_journal() would
 * (bsd/sweet_hfs/core/hfs_journal.c): a phone that was reset has its newest files only there. The same as tools/ios27/hfsget.py.
 */

struct extent {
	uint32_t start, blocks;
};
struct sector {
	uint64_t at;    /* in sectors of 512 bytes from the volume's start */
	uint32_t order; /* later ones win */
	uint8_t *data;
};
struct hfs_folder {
	uint32_t id, parent, name; /* its place in "names" */
	int wanted;                /* 0 not known yet, 1 yes, -1 no */
};
struct hfs_file {
	uint32_t id, parent, name, special, mtime;
	uint64_t size;
	bool link;
	struct extent ext[8];
};
struct hfs_more { /* a file's ninth and later extents */
	uint32_t id, at;
	struct extent ext[8];
};
struct btree {
	struct extent *ext;
	uint32_t count, node, first;
};

#define DROPBOX "/private/var/sweet/dropbox.bin"

static int hfs_card;
static uint32_t hfs_block;
static uint64_t hfs_blocks;
static struct sector *late;
static size_t late_count, late_room;
static char *names;
static size_t names_size, names_room;
static struct hfs_folder *folders;
static size_t folder_count, folder_room;
static struct hfs_file *files;
static size_t file_count, file_room;
static struct hfs_more *more;
static size_t more_count, more_room;

static uint16_t b16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t b32(const uint8_t *p) { return (uint32_t)b16(p) << 16 | b16(p + 2); }
static uint64_t b64(const uint8_t *p) { return (uint64_t)b32(p) << 32 | b32(p + 4); }

static void *grow(void *list, size_t count, size_t *room, size_t each) {
	if (count < *room) return list;
	*room = *room ? *room * 2 : 1024;
	list = realloc(list, *room * each);
	if (!list) die("memory");
	return list;
}

static int by_place(const void *a, const void *b) {
	const struct sector *x = a, *y = b;
	if (x->at != y->at) return x->at < y->at ? -1 : 1;
	return x->order < y->order ? -1 : x->order > y->order;
}

/* Bytes of the volume as the card has them, any place and size. */
static void volume_raw(uint64_t at, uint8_t *to, size_t size) {
	if (at + size > (map.nblocks - 1) * BLOCK || at + size < at) die("the volume points outside the file");
	while (size) {
		uint32_t in = at % BLOCK, blocks = (in + size + BLOCK - 1) / BLOCK;
		if (blocks > PIECE / BLOCK) blocks = PIECE / BLOCK;
		size_t n = blocks * (size_t)BLOCK - in;
		if (n > size) n = size;
		read_card(hfs_card, at / BLOCK, blocks, again);
		memcpy(to, again + in, n);
		at += n, to += n, size -= n;
	}
}

/* The same with the journal's newer sectors; at and size in sectors. */
static void volume(uint64_t at, uint8_t *to, size_t size) {
	volume_raw(at, to, size);
	uint64_t first = at / 512, end = (at + size) / 512;
	size_t lo = 0, hi = late_count;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		if (late[mid].at < first) lo = mid + 1;
		else hi = mid;
	}
	for (; lo < late_count && late[lo].at < end; lo++) memcpy(to + (late[lo].at - first) * 512, late[lo].data, 512);
}

static uint32_t journal_sum(const uint8_t *b, size_t size) {
	uint32_t c = 0;
	while (size--) c = c << 8 ^ (c + *b++);
	return ~c;
}

static void journal(const uint8_t *head) {
	uint8_t info[52];
	struct {
		uint32_t magic, endian;
		uint64_t start, end, size;
		uint32_t block, sum, header, number;
	} h;
	if (!(b32(head + 4) & 0x2000)) return;
	volume_raw((uint64_t)b32(head + 12) * hfs_block, info, sizeof info);
	uint64_t first = b64(info + 36);
	volume_raw(first, (uint8_t *)&h, sizeof h);
	if (h.magic != 0x4a4e4c78 || h.start == h.end || h.header < 512 || h.header >= h.size || h.size > 1u << 30 || h.block < 512 || h.block >= h.size ||
	    h.start > h.size || h.end > h.size)
		return;
	uint8_t *all = malloc(h.size), *b = malloc(h.block);
	if (!all || !b) die("memory");
	volume_raw(first, all, h.size);
#define WRAP(x) ((x) < h.size ? (x) : h.header + ((x)-h.size))
	uint64_t at = WRAP(h.start);
	uint32_t last = 0, order = 0;
	bool past = false;
	for (uint32_t turns = 0; turns < h.size / h.block; turns++) { /* past "end" too, as long as the numbers go on */
		uint32_t sum, used, number, zero = 0;
		uint16_t room, count;
		for (uint32_t i = 0; i < h.block; i++) b[i] = all[WRAP(at + i)];
		memcpy(&room, b, 2), memcpy(&count, b + 2, 2), memcpy(&used, b + 4, 4), memcpy(&sum, b + 8, 4), memcpy(&number, b + 28, 4);
		memcpy(b + 8, &zero, 4);
		if (journal_sum(b, 32) != sum || !count || count > room || 16 + 16u * count > h.block || !used || used >= h.size) break;
		if ((last && number && number != last && number != last + 1) || (past && !number)) break;
		last = number;
		uint64_t to = WRAP(at + h.block);
		for (uint16_t i = 1; i < count; i++) {
			int64_t where;
			int32_t n;
			memcpy(&where, b + 16 + 16 * i, 8), memcpy(&n, b + 24 + 16 * i, 4);
			if (n <= 0 || n % 512 || (uint64_t)n >= h.size) break;
			for (int32_t k = 0; where != -1 && k < n; k += 512) {
				late = grow(late, late_count, &late_room, sizeof *late);
				uint8_t *data = malloc(512);
				if (!data) die("memory");
				for (int j = 0; j < 512; j++) data[j] = all[WRAP(to + k + j)];
				late[late_count++] = (struct sector){(where * h.header + k) / 512, order++, data};
			}
			to = WRAP(to + n);
		}
		at = WRAP(at + used);
		past = past || at == WRAP(h.end);
	}
	free(all);
	free(b);
	qsort(late, late_count, sizeof *late, by_place);
	size_t kept = 0;
	for (size_t i = 0; i < late_count; i++) {
		if (kept && late[kept - 1].at == late[i].at) free(late[--kept].data);
		late[kept++] = late[i];
	}
	late_count = kept;
}

static void extents(const uint8_t *from, struct extent *to) {
	for (int i = 0; i < 8; i++) to[i] = (struct extent){b32(from + 8 * i), b32(from + 8 * i + 4)};
}

/* size bytes of a fork; sectors */
static void fork_read(const struct extent *ext, uint32_t count, uint64_t at, uint8_t *to, size_t size) {
	for (uint32_t i = 0; i < count && size; i++) {
		uint64_t have = (uint64_t)ext[i].blocks * hfs_block;
		if (at >= have) {
			at -= have;
			continue;
		}
		size_t n = have - at < size ? have - at : size;
		volume((uint64_t)ext[i].start * hfs_block + at, to, n);
		to += n, size -= n, at = 0;
	}
	if (size) die("a file of the volume is shorter than it says");
}

static void open_tree(struct btree *t, struct extent *ext, uint32_t count) {
	uint8_t head[512];
	*t = (struct btree){ext, count, 0, 0};
	fork_read(ext, count, 0, head, sizeof head);
	t->node = b16(head + 14 + 18);
	t->first = b32(head + 14 + 10);
	if (t->node < 512 || t->node > 65536 || t->node & (t->node - 1)) die("not a tree of an HFS+ volume");
}

static void records(struct btree *t, void (*each)(const uint8_t *key, const uint8_t *value, uint32_t room)) {
	uint8_t *n = malloc(t->node);
	if (!n) die("memory");
	uint32_t turns = 0;
	for (uint32_t at = t->first; at; at = b32(n)) {
		fork_read(t->ext, t->count, (uint64_t)at * t->node, n, t->node);
		uint32_t count = b16(n + 10);
		if (n[8] != 0xff || count * 2 + 16 > t->node || turns++ > 1u << 22) die("the volume's tree makes no sense at node %u", at);
		for (uint32_t i = 0; i < count; i++) {
			uint32_t a = b16(n + t->node - 2 * (i + 1)), end = b16(n + t->node - 2 * (i + 2)), key;
			if (a < 14 || end > t->node || a + 2 > end) die("the volume's tree makes no sense at node %u", at);
			key = b16(n + a);
			uint32_t value = a + 2 + key + (key & 1);
			if (value >= end) die("the volume's tree makes no sense at node %u", at);
			each(n + a, n + value, end - value);
		}
	}
	free(n);
}

static void each_more(const uint8_t *key, const uint8_t *value, uint32_t room) {
	if (key[2] || room < 64) return; /* the resource fork */
	more = grow(more, more_count, &more_room, sizeof *more);
	more[more_count].id = b32(key + 4);
	more[more_count].at = b32(key + 8);
	extents(value, more[more_count++].ext);
}

/* UTF-16 to UTF-8; a ':' of ours is a '/' there */
static uint32_t keep_name(const uint8_t *key) {
	uint32_t count = b16(key + 6), place = names_size;
	if (2 * count + 6 > b16(key)) die("a name of the volume makes no sense");
	while (names_size + 3 * count + 1 > names_room) {
		names_room = names_room ? names_room * 2 : 1 << 20;
		if (!(names = realloc(names, names_room))) die("memory");
	}
	for (uint32_t i = 0; i < count; i++) {
		uint32_t c = b16(key + 8 + 2 * i), d = i + 1 < count ? b16(key + 10 + 2 * i) : 0;
		if (c >= 0xd800 && c < 0xdc00 && d >= 0xdc00 && d < 0xe000) c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00), i++;
		if (c == '/') c = ':';
		if (c == 0) c = '_';
		if (c < 0x80) {
			names[names_size++] = c;
		} else if (c < 0x800) {
			names[names_size++] = 0xc0 | c >> 6;
			names[names_size++] = 0x80 | (c & 63);
		} else {
			if (c < 0x10000) names[names_size++] = 0xe0 | c >> 12;
			else names[names_size++] = 0xf0 | c >> 18, names[names_size++] = 0x80 | (c >> 12 & 63);
			names[names_size++] = 0x80 | (c >> 6 & 63);
			names[names_size++] = 0x80 | (c & 63);
		}
	}
	names[names_size++] = 0;
	return place;
}

static void each_folder(const uint8_t *key, const uint8_t *value, uint32_t room) {
	if (b16(value) != 1 || room < 88) return;
	folders = grow(folders, folder_count, &folder_room, sizeof *folders);
	folders[folder_count++] = (struct hfs_folder){b32(value + 8), b32(key + 2), keep_name(key), 0};
}

static int by_id(const void *a, const void *b) {
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

static struct hfs_folder *folder(uint32_t id) { return bsearch(&id, folders, folder_count, sizeof *folders, by_id); }

/* A folder's path, "" for the volume itself. */
static bool folder_path(uint32_t id, char *out, size_t size) {
	struct hfs_folder *f;
	char below[1024] = "", whole[1024];
	for (int deep = 0; id != 2; deep++) {
		if (deep > 64 || !(f = folder(id))) return false;
		if (snprintf(whole, sizeof whole, "/%s%s", names + f->name, below) >= (int)sizeof whole) return false;
		memcpy(below, whole, sizeof below);
		id = f->parent;
	}
	return snprintf(out, size, "%s", below) < (int)size;
}

static uint32_t links_folder;
static int want_count;
static char **want;

static bool wanted(const char *path) {
	for (int i = 0; i < want_count; i++) {
		size_t n = strlen(want[i]);
		while (n && want[i][n - 1] == '/') n--;
		if (!strncmp(path, want[i], n) && (path[n] == '/' || path[n] == 0)) return true;
	}
	return false;
}

static void each_file(const uint8_t *key, const uint8_t *value, uint32_t room) {
	if (b16(value) != 2 || room < 248) return;
	uint32_t parent = b32(key + 2);
	struct hfs_folder *f = folder(parent);
	char path[2048];
	if (parent != links_folder) {
		if (f && !f->wanted) f->wanted = folder_path(parent, path, sizeof path) && wanted(path) ? 1 : -1;
		if (f ? f->wanted < 0 : parent != 2) {
			/* a file named by itself */
			size_t before = names_size, n;
			bool asked = false;
			for (int i = 0; i < want_count && !asked; i++) asked = b16(key + 6) == strlen(want[i]) - (strrchr(want[i], '/') + 1 - want[i]);
			if (!asked || !folder_path(parent, path, sizeof path)) return;
			n = strlen(path);
			uint32_t name = keep_name(key);
			snprintf(path + n, sizeof path - n, "/%s", names + name);
			names_size = before;
			asked = false;
			for (int i = 0; i < want_count && !asked; i++) asked = !strcmp(path, want[i]);
			if (!asked) return;
		}
	}
	if ((b16(value + 42) & 0170000) != 0100000 && b16(value + 42)) return; /* only plain files */
	files = grow(files, file_count, &file_room, sizeof *files);
	struct hfs_file *new = &files[file_count++];
	*new = (struct hfs_file){b32(value + 8), parent, keep_name(key), b32(value + 44), b32(value + 16) - 2082844800u, b64(value + 88),
	                         !memcmp(value + 48, "hlnkhfs+", 8), {{0, 0}}};
	extents(value + 88 + 16, new->ext);
}

static void tar_entry(FILE *out, const char *name, uint64_t size, uint32_t mtime, char type) {
	char h[512];
	size_t n = strlen(name);
	if (n > 99) {
		static const char pad[512];
		tar_entry(out, "././@LongLink", n + 1, 0, 'L');
		fwrite(name, 1, n + 1, out);
		fwrite(pad, 1, (512 - (n + 1) % 512) % 512, out);
	}
	memset(h, 0, sizeof h);
	snprintf(h, 100, "%s", name);
	memcpy(h + 100, "0000644", 8), memcpy(h + 108, "0000000", 8), memcpy(h + 116, "0000000", 8);
	snprintf(h + 124, 12, "%011llo", (unsigned long long)size);
	snprintf(h + 136, 12, "%011o", mtime);
	memset(h + 148, ' ', 8);
	h[156] = type;
	memcpy(h + 257, "ustar", 6), memcpy(h + 263, "00", 2);
	unsigned sum = 0;
	for (int i = 0; i < 512; i++) sum += (uint8_t)h[i];
	snprintf(h + 148, 8, "%06o", sum);
	fwrite(h, 1, sizeof h, out);
}

static void tar_data(FILE *out, const struct extent *ext, uint32_t count, uint64_t size) {
	uint64_t whole = (size + 511) / 512 * 512;
	for (uint64_t at = 0; at < whole;) {
		size_t n = whole - at < PIECE ? whole - at : PIECE;
		fork_read(ext, count, at, piece, n);
		if (at + n == whole) memset(piece + (size - at), 0, whole - size);
		fwrite(piece, 1, n, out);
		at += n;
	}
}

/* All of a file's extents: the eight of its record, then those of the other tree. */
static struct extent *all_extents(uint32_t id, const struct extent *first, uint32_t *count) {
	struct extent *all = malloc((8 + 8 * more_count) * sizeof *all);
	uint32_t n = 0, at = 0;
	if (!all) die("memory");
	for (int i = 0; i < 8 && first[i].blocks; i++) at += first[i].blocks, all[n++] = first[i];
	for (size_t k = 0; k < more_count; k++) { /* the tree is sorted by the block each begins with */
		if (more[k].id != id || more[k].at != at) continue;
		for (int i = 0; i < 8 && more[k].ext[i].blocks; i++) at += more[k].ext[i].blocks, all[n++] = more[k].ext[i];
	}
	*count = n;
	return all;
}

#define LOG_BLOCKS 1025u /* SWEET_LOG_BLOCKS: the kernel keeps its log at the file's end, before the last block */
#define FILE_LIMIT (64ull << 20)

/* The volume's lists: every folder, and the files under the paths asked for. */
static void open_volume(int count, char **paths) {
	uint8_t head[512];
	struct extent ext[8];
	struct btree tree;
	uint32_t n;
	want = paths;
	want_count = count;
	for (int i = 0; i < count; i++)
		if (paths[i][0] != '/') die("%s: a path from the volume's start", paths[i]);
	hfs_card = open(part_path, O_RDONLY | O_DIRECT);
	if (hfs_card < 0) die("%s: %s", part_path, strerror(errno));
	volume_raw(1024, head, sizeof head);
	if (memcmp(head, "HX", 2) && memcmp(head, "H+", 2)) die("no HFS+ volume in the file");
	hfs_block = b32(head + 40);
	hfs_blocks = b32(head + 44);
	if (hfs_block < 512 || hfs_block & (hfs_block - 1) || hfs_block > 65536 || hfs_blocks * hfs_block > (map.nblocks - 1) * BLOCK) die("the volume's header makes no sense");
	journal(head);
	volume(1024, head, sizeof head);
	printf("the volume: %llu MiB, %llu free, %zu sectors still in its journal\n", (unsigned long long)(hfs_blocks * hfs_block >> 20),
	       (unsigned long long)b32(head + 48) * hfs_block >> 20, late_count);
	extents(head + 192 + 16, ext);
	open_tree(&tree, ext, 8);
	if (tree.first) records(&tree, each_more);
	extents(head + 272 + 16, ext);
	struct extent *catalogue = all_extents(4, ext, &n);
	open_tree(&tree, catalogue, n);
	records(&tree, each_folder);
	qsort(folders, folder_count, sizeof *folders, by_id);
	for (size_t i = 0; i < folder_count; i++)
		if (folders[i].parent == 2 && !strcmp(names + folders[i].name, "____HFS+ Private Data")) links_folder = folders[i].id;
	records(&tree, each_file);
	free(catalogue);
}

/* The file that a hard link stands for, or NULL. */
static const struct hfs_file *linked(const struct hfs_file *f) {
	char inode[32];
	snprintf(inode, sizeof inode, "iNode%u", f->special);
	for (size_t k = 0; k < file_count; k++)
		if (files[k].parent == links_folder && !strcmp(names + files[k].name, inode)) return &files[k];
	return NULL;
}

static void get(const char *tar, int count, char **paths) {
	static char *usual[] = {"/private/var/mobile/Library/Logs", "/private/var/root/Library/Logs", "/private/var/logs", "/private/var/log",
	                        "/private/var/tmp", "/private/var/sweet", "/private/var/db/PanicReporter", "/Library/Logs"};
	FILE *out = fopen(tar, "wb");
	if (!out) die("%s: %s", tar, strerror(errno));
	hfs_card = open(part_path, O_RDONLY | O_DIRECT);
	if (hfs_card < 0) die("%s: %s", part_path, strerror(errno));
	uint64_t log = map.nblocks - 1 - LOG_BLOCKS;
	tar_entry(out, "log-area.bin", LOG_BLOCKS * (uint64_t)BLOCK, 0, '0');
	for (uint32_t b = 0; b < LOG_BLOCKS; b += PIECE / BLOCK) {
		uint32_t n = LOG_BLOCKS - b < PIECE / BLOCK ? LOG_BLOCKS - b : PIECE / BLOCK;
		read_card(hfs_card, log + b, n, piece);
		if (b == 0) printf("the kernel's log: %s\n", memcmp(piece, "SWEETLOG", 8) ? "none (iOS did not get as far as the card)" : "there");
		fwrite(piece, 1, n * (size_t)BLOCK, out);
	}
	fflush(out);
	close(hfs_card);
	open_volume(count ? count : (int)(sizeof usual / sizeof usual[0]), count ? paths : usual);

	uint32_t taken = 0, left = 0, n;
	uint64_t bytes = 0;
	for (size_t i = 0; i < file_count; i++) {
		const struct hfs_file *f = &files[i], *body = f;
		char path[2048];
		if (f->parent == links_folder || !folder_path(f->parent, path, sizeof path)) continue;
		size_t at = strlen(path);
		snprintf(path + at, sizeof path - at, "/%s", names + f->name);
		if (f->link && !(body = linked(f))) continue;
		if (!strcmp(path, DROPBOX)) continue;
		if (body->size > FILE_LIMIT) {
			printf("left out, %llu MiB: %s\n", (unsigned long long)body->size >> 20, path);
			left++;
			continue;
		}
		struct extent *all = all_extents(body->id, body->ext, &n);
		uint64_t have = 0;
		for (uint32_t k = 0; k < n; k++) have += (uint64_t)all[k].blocks * hfs_block;
		tar_entry(out, path + 1, have < body->size ? have : body->size, f->mtime, '0');
		tar_data(out, all, n, have < body->size ? have : body->size);
		free(all);
		taken++, bytes += body->size;
	}
	memset(piece, 0, 1024);
	fwrite(piece, 1, 1024, out);
	if (ferror(out) || fclose(out)) die("%s: %s", tar, strerror(errno));
	printf("%s: the log and %u files, %llu KiB%s\n", tar, taken, (unsigned long long)bytes >> 10, left ? ", some left out" : "");
}

/*
 * A package of new files (tools/ios27/drop) into the blocks of the volume's own dropbox.bin, which was made for that, whole and empty, with the
 * volume. iOS's volume has no other change: neither its lists nor its journal know. The first block, with the package's head, goes last.
 */
static void drop(const char *package) {
	static char *box[] = {DROPBOX};
	int in = open(package, O_RDONLY), card;
	struct stat st;
	uint8_t head[64];
	uint32_t n;
	uint64_t length, number;
	if (in < 0 || fstat(in, &st)) die("%s: %s", package, strerror(errno));
	if (pread(in, head, sizeof head, 0) != sizeof head || memcmp(head, "SWDROP01", 8)) die("%s is not a package", package);
	memcpy(&number, head + 8, 8), memcpy(&length, head + 16, 8);
	if (length + 64 != (uint64_t)st.st_size) die("%s is cut short: copy it again", package);
	open_volume(1, box);
	const struct hfs_file *f = NULL;
	for (size_t i = 0; i < file_count; i++)
		if (files[i].parent != links_folder && !files[i].link) f = &files[i];
	if (!f) die("no %s in the volume", DROPBOX);
	if (f->size < (uint64_t)st.st_size) die("the package has %llu MiB, there is room for %llu", (unsigned long long)st.st_size >> 20, (unsigned long long)f->size >> 20);
	struct extent *all = all_extents(f->id, f->ext, &n);
	card = open(part_path, O_RDWR | O_DIRECT);
	if (card < 0) die("%s: %s", part_path, strerror(errno));
	for (int turn = 0; turn < 2; turn++) { /* everything but the first block, then that */
		uint64_t at = 0;
		for (uint32_t k = 0; k < n && at < (uint64_t)st.st_size; k++) {
			uint64_t first = (uint64_t)all[k].start * hfs_block / BLOCK, blocks = (uint64_t)all[k].blocks * hfs_block / BLOCK;
			if (first + blocks > map.nblocks - 1 - LOG_BLOCKS) die("the volume points outside the file");
			for (uint64_t b = 0; b < blocks && at < (uint64_t)st.st_size;) {
				uint32_t c = blocks - b < PIECE / BLOCK ? blocks - b : PIECE / BLOCK;
				if (at == 0) c = 1;
				memset(piece, 0, c * (size_t)BLOCK);
				ssize_t got = pread(in, piece, c * (size_t)BLOCK, at);
				if (got <= 0) die("%s: %s", package, strerror(errno));
				if ((at == 0) == (turn == 1)) write_card(card, first + b, c);
				b += c, at += c * (uint64_t)BLOCK;
				if (turn == 1) break;
			}
			if (turn == 1) break;
		}
		if (fsync(card)) die("fsync: %s", strerror(errno));
	}
	printf("package %llu is in the volume: iOS takes it at its next start\n", (unsigned long long)number);
}

/*
 * Words of a file of iOS's changed where they are: OFFSET OLD NEW, hexadecimal, each a 32-bit word as the processor reads it. For a fix of a few
 * instructions in the shared cache, which would otherwise be another 10 GB. Only the file's own blocks are written, and nothing at all unless every
 * word is the old one or already the new one. The volume's lists and journal do not know: neither size, place nor date of the file change.
 */
static void poke(int args, char **words) {
	struct word {
		uint64_t at, block; /* in the file; which block of the volume's */
		uint32_t in, old, new;
		char *path;
		bool done;
	} *w = calloc(args / 3 + 1, sizeof *w);
	char **paths = calloc(args, sizeof *paths), *path = NULL;
	struct extent *all = NULL;
	uint32_t n = 0, left = 0;
	uint64_t size = 0;
	int count = 0, path_count = 0;
	if (!w || !paths) die("memory");
	for (int i = 0; i < args; i++) {
		bool known = false;
		if (words[i][0] != '/') continue;
		for (int k = 0; k < path_count; k++) known |= !strcmp(paths[k], words[i]);
		if (!known) paths[path_count++] = words[i];
	}
	open_volume(path_count, paths);
	for (int a = 0; a < args; a += 3, count++) {
		char *end[3];
		if (words[a][0] == '/') {
			const struct hfs_file *f = NULL;
			path = words[a++];
			for (size_t i = 0; i < file_count; i++) {
				char whole[2048];
				if (files[i].parent == links_folder || !folder_path(files[i].parent, whole, sizeof whole)) continue;
				size_t at = strlen(whole);
				snprintf(whole + at, sizeof whole - at, "/%s", names + files[i].name);
				if (!strcmp(whole, path)) f = &files[i];
			}
			if (f && f->link) f = linked(f);
			if (!f) die("no file %s in the volume", path);
			all = all_extents(f->id, f->ext, &n);
			size = f->size;
		}
		if (!path || a + 3 > args) die("/IOS/PATH OFFSET OLD NEW [OFFSET OLD NEW...]");
		struct word *x = &w[count];
		x->path = path;
		x->at = strtoull(words[a], &end[0], 16);
		x->old = strtoul(words[a + 1], &end[1], 16);
		x->new = strtoul(words[a + 2], &end[2], 16);
		if (*end[0] || *end[1] || *end[2] || x->at % 4 || x->at + 4 > size) die("%s %s %s: OFFSET OLD NEW, inside the file", words[a], words[a + 1], words[a + 2]);
		uint64_t at = x->at, place = 0;
		for (uint32_t k = 0; k < n && !place; k++) {
			uint64_t have = (uint64_t)all[k].blocks * hfs_block;
			if (at < have) place = (uint64_t)all[k].start * hfs_block + at;
			else at -= have;
		}
		if (!place) die("a file of the volume is shorter than it says");
		x->block = place / BLOCK, x->in = place % BLOCK;
		if (x->block >= map.nblocks - 1 - LOG_BLOCKS) die("the volume points outside the file");
		for (size_t k = 0; k < late_count; k++)
			if (late[k].at / (BLOCK / 512) == x->block) die("the journal still has something for this place: start iOS once more, then again");
		uint32_t now;
		read_card(hfs_card, x->block, 1, piece);
		memcpy(&now, piece + x->in, 4);
		x->done = now == x->new;
		if (!x->done && now != x->old) die("%s +%llx: %08x, not %08x: nothing changed", path, (unsigned long long)x->at, now, x->old);
		left += !x->done;
	}
	int card = open(part_path, O_RDWR | O_DIRECT);
	if (card < 0) die("%s: %s", part_path, strerror(errno));
	for (int i = 0; i < count; i++) {
		if (!w[i].done) {
			read_card(card, w[i].block, 1, piece);
			memcpy(piece + w[i].in, &w[i].new, 4);
			write_card(card, w[i].block, 1);
		}
		printf("%s +%llx: %08x %s\n", w[i].path, (unsigned long long)w[i].at, w[i].new, w[i].done ? "was there already" : "written and read back");
	}
	if (fsync(card)) die("fsync: %s", strerror(errno));
	close(card);
	printf("%u of %d words changed\n", left, count);
}
