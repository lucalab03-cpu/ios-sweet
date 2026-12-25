# iosfile: iOS's volume as a file of Android's

iOS 27 beside iOS 16 and Android, with no new partitioning: its volume is one preallocated, pinned file in Android's userdata (f2fs over
dm-default-key). iOS's kernel does not know f2fs: it gets the list of the file's runs in the device tree and reads and writes the card there and
nowhere else.

- `iosfile.c`: the program for the phone (Android, root). What it can do is at the top of the file. `look` and `test` are harmless; `make` takes
  the room, `fill` writes the image to the card itself (Android's encryption would otherwise be over it), `put` is for before every start. The image
  comes whole or in the compressed parts of `../ios27/pack.py`, all checked before the first write.
- `hfsread.c`: `get`, the kernel's log and iOS's own logs out of the volume into a tar; `drop`, a package of new files into it (`../ios27/drop`; `pack` makes one
  on the phone, of Android's own files and of other packages: byte for byte what `mkdrop.py` makes, but for its number, which comes from what is in it); `poke`, single words of a file where it is, if they are the
  old ones: a fix of a few instructions in the shared cache without another 10 GB (`../ios27/correzioni.txt`, put in by `../ios27/ios27.sh avvia`).
- `../payload-map.py`: makes the room for the list in a payload. Until `iosfile put` has filled it the kernel refuses the root.
- `xnu27/lamu.patch`, `bsd/dev/sweet_ufs.c`: `ufs_file_map()`. The list needs its own checksum, the partition's place, runs inside the partition and not
  over each other, and the file's last block, which `fill` wrote on the card ("SWEETEND" + the list's checksum). Otherwise: no root.

Android does the same for its "dynamic system updates" (platform/system/core, fs_mgr/libfiemap), below the same encryption.

    # zstddeclib.c: facebook/zstd v1.5.6, build/single_file_libs/create_single_file_decoder.sh
    aarch64-linux-gnu-gcc -O2 -static -s -I DIRECTORY_OF_ZSTDDECLIB -o iosfile iosfile.c

Tried on a computer (2026-12-24), Linux 6.8 in QEMU, f2fs on dm-crypt on a partition: the place proven; 300 MB written; the file system filled to 92 %, six rounds of
writing and deleting with f2fs's cleaner called by hand, mounted again: same runs, same bytes on the card, fsck.f2fs without a complaint. Not on the phone yet.
What it cannot rule out: another program of Android's that unpins the file, or a factory reset, which takes it away.
