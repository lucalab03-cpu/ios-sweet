/*
 * The outbox: the second half of the dropbox file. The logs in /var/tmp are copied there while iOS runs, so that they can be
 * read from Android (raw blocks) without a 50 minute image read. Header: "SWOUT001", u64 length, then the text.
 *
 * Written in pieces through a 256 KB buffer (2026-11-25): the whole 32 MB outbox in one static buffer grew with /var/tmp until
 * jetsam killed sweet-boot for its per-process limit ("CRASH sweet-boot sig 9 ... reason ns 1 code 0x7" in every boot of
 * 2026-11-24 evening), and from then on the outbox was never refreshed. Each file gives at most its last 1 MB; the header goes
 * last, once the length is known.
 *
 * 2026-12-24 (round 91): it was full of logs of weeks ago, and written anew as a whole every 10 seconds of every boot: 32 MB,
 * some 11 GB an hour, each piece with the storage locked against the interface. Now a file is taken if it was written to in the
 * last days (OUTBOX_DAYS by the phone's own clock, before or after: a clock that was wrong once leaves files from the future), the
 * nearest to now first up to OUTBOX_BUDGET. Those nobody writes to any more go in first, the others after them by name, and a
 * piece that is the same as the one written there before is left alone.
 *
 * Plain C, tried on a computer (OUTBOX_DIR and the like can be set).
 */
#ifndef OUTBOX_DIR
#define OUTBOX_DIR "/var/tmp"
#define OUTBOX_LIST "/var/sweet/outbox.list"
#endif
#define OUTBOX_DAYS 2
#define OUTBOX_SETTLED 600              /* seconds without a write: nobody writes to it any more */
#define OUTBOX_BUDGET (16u << 20)
#define OUTBOX_FILES 1500
#define OUTBOX_PIECE (256u << 10)
#define OUTBOX_PER_FILE (1u << 20)

struct outbox_file {
	char path[300];
	off_t size;
	time_t written;
};

static struct {
	struct outbox_file files[OUTBOX_FILES];
	unsigned count;
	char piece[OUTBOX_PIECE];
	uint64_t sums[OUTBOX_MAX / OUTBOX_PIECE + 1];   /* of the pieces as they are in the file; 0: not known */
	uint64_t length;                                /* as the header has it */
	size_t fill;
	uint64_t at;                                    /* of the piece's first byte, header excluded */
	uint64_t wrote;                                 /* bytes, since the program began */
	bool failed;
} outbox;

static uint64_t
outbox_sum(const char *p, size_t n)
{
	uint64_t sum = UINT64_C(0x9e3779b97f4a7c15) ^ n, word;

	for (; n >= 8; p += 8, n -= 8) {
		memcpy(&word, p, 8);
		sum = (sum ^ word) * UINT64_C(0xff51afd7ed558ccd);
		sum ^= sum >> 32;
	}
	for (; n > 0; p++, n--) {
		sum = (sum ^ (uint8_t)*p) * UINT64_C(0x100000001b3);
	}
	return sum | 1;
}

/* the piece is written if it is not there yet */
static void
outbox_flush(int fd)
{
	const unsigned k = (unsigned)(outbox.at / OUTBOX_PIECE);

	if (outbox.fill == 0 || outbox.failed) {
		return;
	}
	const uint64_t sum = outbox_sum(outbox.piece, outbox.fill);
	if (outbox.sums[k] != sum) {
		outbox.sums[k] = 0;
		if (pwrite(fd, outbox.piece, outbox.fill, (off_t)(OUTBOX_OFFSET + 16 + outbox.at)) != (ssize_t)outbox.fill) {
			outbox.failed = true;
			return;
		}
		outbox.sums[k] = sum;
		outbox.wrote += outbox.fill;
	}
	outbox.at += outbox.fill;
	outbox.fill = 0;
}

static void
outbox_put(int fd, const char *p, size_t n)
{
	while (n > 0 && !outbox.failed) {
		const size_t some = n < OUTBOX_PIECE - outbox.fill ? n : OUTBOX_PIECE - outbox.fill;

		memcpy(outbox.piece + outbox.fill, p, some);
		outbox.fill += some;
		p += some;
		n -= some;
		if (outbox.fill == OUTBOX_PIECE) {
			outbox_flush(fd);
		}
	}
}

static void
outbox_add(const char *dir, const char *name)
{
	struct stat st;

	if (outbox.count == OUTBOX_FILES) {
		return;
	}
	struct outbox_file *f = &outbox.files[outbox.count];
	const int n = snprintf(f->path, sizeof(f->path), "%s%s%s", dir ? dir : "", dir ? "/" : "", name);

	if (n <= 0 || n >= (int)sizeof(f->path) || stat(f->path, &st) != 0 || !S_ISREG(st.st_mode)) {
		return;
	}
	f->size = st.st_size;
	f->written = st.st_mtime;
	outbox.count++;
}

static time_t outbox_now;

static time_t
outbox_away(const struct outbox_file *f)
{
	return f->written > outbox_now ? f->written - outbox_now : outbox_now - f->written;
}

/* which to take: the nearest to now first */
static int
outbox_nearer(const void *a, const void *b)
{
	const time_t x = outbox_away(a), y = outbox_away(b);

	return x != y ? (x < y ? -1 : 1) : strcmp(((const struct outbox_file *)a)->path, ((const struct outbox_file *)b)->path);
}

/* their order in the outbox: what no longer changes, then the rest, each by name */
static int
outbox_order(const void *a, const void *b)
{
	const bool x = outbox_away(a) > OUTBOX_SETTLED, y = outbox_away(b) > OUTBOX_SETTLED;

	return x != y ? (x ? -1 : 1) : strcmp(((const struct outbox_file *)a)->path, ((const struct outbox_file *)b)->path);
}

static void
outbox_copy(int fd, const struct outbox_file *f)
{
	static char part[64 << 10];
	char head[400];
	const int in = open(f->path, O_RDONLY);

	if (in < 0) {
		return;
	}
	const off_t size = lseek(in, 0, SEEK_END);
	off_t at = size > (off_t)OUTBOX_PER_FILE ? size - (off_t)OUTBOX_PER_FILE : 0;
	/* (not beyond the size read here: a log that is written to all the time would have no end) */
	const bool own = strncmp(f->path, OUTBOX_DIR "/", sizeof(OUTBOX_DIR)) == 0;
	const int n = own ? snprintf(head, sizeof(head), "\n===== %s =====\n", f->path + sizeof(OUTBOX_DIR)) :
	    snprintf(head, sizeof(head), "\n===== %s (last %lld of %lld bytes) =====\n", f->path, (long long)(size - at), (long long)size);
	outbox_put(fd, head, n < (int)sizeof(head) ? (size_t)n : sizeof(head) - 1);
	while (at < size) {
		const size_t want = size - at < (off_t)sizeof(part) ? (size_t)(size - at) : sizeof(part);
		const ssize_t got = pread(in, part, want, at);

		if (got <= 0) {
			break;
		}
		outbox_put(fd, part, (size_t)got);
		at += got;
	}
	close(in);
}

static void
write_outbox(void)
{
	static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;         /* main() writes a last one while the thread may be at it */
	DIR *d;
	struct dirent *e;
	FILE *list;
	uint64_t all = 0;
	unsigned take = 0;

	pthread_mutex_lock(&one);
	const int fd = open(DROPBOX, O_WRONLY);
	if (fd < 0) {
		pthread_mutex_unlock(&one);
		return;
	}
	outbox.count = 0;
	outbox.fill = 0;
	outbox.at = 0;
	outbox.failed = false;
	if ((d = opendir(OUTBOX_DIR)) != NULL) {
		while ((e = readdir(d)) != NULL) {
			if (strncmp(e->d_name, "malitest", 8) == 0 || strncmp(e->d_name, "gltest", 6) == 0 || strncmp(e->d_name, "sweet", 5) == 0) {
				outbox_add(OUTBOX_DIR, e->d_name);
			}
		}
		closedir(d);
	}
	/* 2026-11-26: files elsewhere, named one absolute path a line (what launchd keeps writing to its log, seen as it is now) */
	if ((list = fopen(OUTBOX_LIST, "r")) != NULL) {
		char want[300];

		while (fgets(want, sizeof(want), list) != NULL) {
			want[strcspn(want, "\r\n")] = 0;
			if (want[0] == '/') {
				outbox_add(NULL, want);
			}
		}
		fclose(list);
	}
	outbox_now = time(NULL);
	qsort(outbox.files, outbox.count, sizeof(outbox.files[0]), outbox_nearer);
	while (take < outbox.count) {
		const struct outbox_file *f = &outbox.files[take];

		all += 400 + (uint64_t)(f->size < (off_t)OUTBOX_PER_FILE ? f->size : (off_t)OUTBOX_PER_FILE);
		if (all > OUTBOX_BUDGET || outbox_away(f) > OUTBOX_DAYS * 86400) {
			break;
		}
		take++;
	}
	qsort(outbox.files, take, sizeof(outbox.files[0]), outbox_order);
	for (unsigned i = 0; i < take; i++) {
		outbox_copy(fd, &outbox.files[i]);
	}
	outbox_flush(fd);
	if (!outbox.failed && outbox.at != outbox.length) {
		/* the next block is zeroed so that a shorter outbox does not show an older tail, then the header */
		static const char zero[4096];
		char head[16];

		if (outbox.at + 16 + sizeof(zero) <= OUTBOX_MAX && outbox.at < outbox.length) {
			(void)pwrite(fd, zero, sizeof(zero), (off_t)(OUTBOX_OFFSET + 16 + outbox.at));
			memset(&outbox.sums[outbox.at / OUTBOX_PIECE], 0, sizeof(outbox.sums) - outbox.at / OUTBOX_PIECE * sizeof(outbox.sums[0]));
		}
		memcpy(head, "SWOUT001", 8);
		memcpy(head + 8, &outbox.at, 8);
		if (pwrite(fd, head, sizeof(head), OUTBOX_OFFSET) == (ssize_t)sizeof(head)) {
			outbox.length = outbox.at;
		}
	}
	if (outbox.failed) {
		outbox.length = 0;
	}
	fsync(fd);
	close(fd);
	pthread_mutex_unlock(&one);
}
