package aea

// Not from blacktop/ipsw: an archive read at any place, over any io.ReaderAt (tools/ios27/fromapple).

import (
	"context"
	"fmt"
	"io"
	"sync"
)

// Archive is a decrypted view of a symmetric AEA archive.
type Archive struct {
	Key      []byte
	r        io.ReaderAt
	root     RootHeader
	segments []decryptSegment
	mu       sync.Mutex
	kept     map[int][]byte
	order    []int
	pool     sync.Pool
}

// Open reads the list of the archive's segments. Without a key, its own metadata say where Apple's key server has it; a file of such
// keys (JSON, name: PEM) can stand in for the server.
func Open(r io.ReaderAt, size int64, key []byte, keys string) (*Archive, error) {
	if key == nil {
		metadata, err := ReadMetadata(r, size)
		if err != nil {
			return nil, err
		}
		if key, err = metadata.SymmetricKey(nil, keys, "", false); err != nil {
			return nil, err
		}
	}
	mainKey, root, mac, offset, err := readPrologue(r, size, key)
	if err != nil {
		return nil, err
	}
	checksum, err := validateRoot(root, size)
	if err != nil {
		return nil, err
	}
	a := &Archive{Key: key, r: r, root: root, kept: map[int][]byte{}}
	a.pool.New = func() any { return new(segmentDecoder) }
	_, _, err = walkSegments(context.Background(), r, offset, size, mainKey, mac, root, checksum, func(s decryptSegment) error {
		a.segments = append(a.segments, s)
		return nil
	})
	return a, err
}

func (a *Archive) Size() int64        { return int64(a.root.FileSize) }
func (a *Archive) SegmentSize() int64 { return int64(a.root.SegmentSize) }
func (a *Archive) String() string {
	return fmt.Sprintf("%d bytes, %d segments of %d, compression %q", a.root.FileSize, len(a.segments), a.root.SegmentSize, rune(a.root.Compression))
}

// Where says where segment i lies in the archive.
func (a *Archive) Where(i int) (int64, int64) {
	return a.segments[i].input, int64(a.segments[i].header.CompressedSize)
}

// Segment decrypts, checks and opens one segment. The result is the caller's.
func (a *Archive) Segment(i int) ([]byte, error) {
	d := a.pool.Get().(*segmentDecoder)
	defer a.pool.Put(d)
	plain, err := d.decrypt(a.r, a.segments[i], a.root.Compression, a.root.Checksum)
	if err != nil {
		return nil, err
	}
	return append([]byte(nil), plain...), nil
}

// ReadAt keeps the last 32 segments.
func (a *Archive) ReadAt(p []byte, off int64) (int, error) {
	n := 0
	for n < len(p) {
		if off >= a.Size() {
			return n, io.EOF
		}
		i := int(off / a.SegmentSize())
		a.mu.Lock()
		s := a.kept[i]
		a.mu.Unlock()
		if s == nil {
			var err error
			if s, err = a.Segment(i); err != nil {
				return n, err
			}
			a.mu.Lock()
			if a.kept[i] == nil {
				a.kept[i] = s
				a.order = append(a.order, i)
				if len(a.order) > 32 {
					delete(a.kept, a.order[0])
					a.order = a.order[1:]
				}
			}
			a.mu.Unlock()
		}
		k := copy(p[n:], s[off%a.SegmentSize():])
		n, off = n+k, off+int64(k)
	}
	return n, nil
}
