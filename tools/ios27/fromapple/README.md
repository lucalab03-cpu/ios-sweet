# fromapple: iOS 27's volume, made on the phone out of Apple's own download

The volume that stage.py, cache.sh, tune.sh and mkhfs.py make (16 GB) cannot be given to anyone, and is too much to carry about. Nearly all of it is in Apple's restore
image, though: so the computer writes down where each 4 KiB block of the volume comes from (a *recipe*), and the phone gets the restore image from Apple's server and puts
the volume together by itself.

    go build -o fromapple .                                                          # on the computer
    CGO_ENABLED=1 GOARCH=arm64 CC=aarch64-linux-gnu-gcc go build -ldflags '-s -w -extldflags=-static' -tags netgo,osusergo -o fromapple-arm64 .    # for Android

    fromapple make IPSW VOLUME OFFSET RECIPE DISK.dmg.aea...     the recipe of the volume that begins at byte OFFSET of a file
    fromapple follow IPSW RECIPE OUT                             the volume again, checked (SHA-256 of every 4 MiB); then `iosfile fill FILE OUT`

IPSW is a file or a web address: of an address only the pieces that are needed are fetched, 10 of 11 GB. Nothing needs to fit in memory; OUT is a sparse file.
A `follow` that was broken off is started again with the same words: the pieces that are right in OUT already are not fetched again.

A block of the volume is one of: a block of one of the disks inside the restore image (the big files, the shared cache); a block of a file that Apple's disk holds
compressed (zlib or LZBITMAP in the resource fork, or inside the attribute), opened; either of them with some 32-bit words changed (what cache.sh and tune.sh rewrite); zeros; or
something that no disk has (the catalog, our own files, what iOS itself wrote): only those are in the recipe as they are.

- `aea/`: Apple's encrypted archives, from github.com/blacktop/ipsw (MIT). The key comes from Apple's key server, as for everyone; FROMAPPLE_KEYS=FILE (JSON, name: PEM)
  stands in for it. A recipe keeps the disks' keys: like the volume, it is not for git, not for CI.
- `apfs.go`: as much of APFS as it takes to find the compressed files, after Apple's "Apple File System Reference".

Seen on 24/12/2026 with 24A446's volume that never started (15.3 GB in use of 24 GB): recipe 99 MB, 207 MB of it in none of the disks (half: the volume's catalog),
1.1 million changed blocks with 45 million words; made in 4 minutes, followed in 75 seconds on a computer with a fast line, every sum right. A volume that had started
twice gave a recipe of 393 MB (logs, caches, databases), half of it because LZBITMAP was not read yet.
