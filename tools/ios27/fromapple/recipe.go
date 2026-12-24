package main

import (
	"bytes"
	"compress/zlib"
	"crypto/sha256"
	"encoding/gob"
	"fmt"
	"io"
	"os"
	"slices"
	"sync"

	"github.com/klauspost/compress/zstd"
)

// Blocks of the sources are numbered in one row: first the disks' own, one disk after the other, then those of every file that a disk holds
// compressed, opened, the last block of each filled up with zeros. A recipe says from which of them every block of the volume is copied,
// which 32-bit words are different then, and what none of the sources has.

type File struct {
	Disk    int
	Kind    uint32
	Size    int64
	Inline  int64
	Length  int64
	Extents []extentG
	First   int64 // its first block in the row
}

type extentG struct{ Logical, Phys, Length int64 }

type Run struct{ To, From, Count uint32 } // From == zeros: nothing but zeros

type Patch struct {
	To    uint32
	Index []uint16
	Word  []uint32
}

type Literal struct {
	To   uint32
	Data []byte
}

type Recipe struct {
	Blocks   int64
	Names    []string
	Keys     [][]byte
	Files    []File
	Runs     []Run
	Patches  []Patch
	Literals []Literal
	Sums     map[uint32][32]byte // of the blocks written, per piece of 1024, one after the other
}

const (
	zeros  = ^uint32(0)
	stride = 1024
	chunk  = 65536
)

type source struct {
	disks []io.ReaderAt
	first []int64
	total int64
	files []File
	keys  [][]byte
}

func (s *source) add(d io.ReaderAt, size int64) {
	s.disks, s.first = append(s.disks, d), append(s.first, s.total)
	s.total += (size + block - 1) / block
}

func blocks(size int64) int64 { return (size + block - 1) / block }

// pieces reads the parts [from, to) of a compressed file's resource fork.
func (s *source) fork(f *File, from, to int64) ([]byte, error) {
	p := make([]byte, to-from)
	for _, e := range f.Extents {
		a, b := max(from, e.Logical), min(to, e.Logical+e.Length)
		if a < b {
			if _, err := s.disks[f.Disk].ReadAt(p[a-from:b-from], e.Phys*block+a-e.Logical); err != nil {
				return nil, err
			}
		}
	}
	return p, nil
}

func inflate(in []byte, size int64) ([]byte, error) {
	if len(in) > 0 && in[0]&15 == 15 { // stored as it is
		return in[1:], nil
	}
	z, err := zlib.NewReader(bytes.NewReader(in))
	if err != nil {
		return nil, err
	}
	out := make([]byte, size)
	_, err = io.ReadFull(z, out)
	return out, err
}

// open gives the blocks of file f, opened.
func (s *source) open(f *File) ([]byte, error) {
	out := make([]byte, 0, blocks(f.Size)*block)
	switch f.Kind {
	case 3, 9: // beside the file's name, or in a stream of its own
		in := make([]byte, f.Length)
		if _, err := s.disks[f.Disk].ReadAt(in, f.Inline); err != nil {
			return nil, err
		}
		if f.Kind == 9 {
			out = append(out, in[1:]...)
			break
		}
		p, err := inflate(in, f.Size)
		if err != nil {
			return nil, err
		}
		out = append(out, p...)
	case 4: // chunks of 64 KiB in the resource fork
		head, err := s.fork(f, 0, 16)
		if err != nil {
			return nil, err
		}
		base := int64(be(head)) + 4
		b, err := s.fork(f, base, base+4+(f.Size+chunk-1)/chunk*8)
		if err != nil {
			return nil, err
		}
		n := int64(le.Uint32(b))
		if n != (f.Size+chunk-1)/chunk {
			return nil, fmt.Errorf("%d chunks for %d bytes", n, f.Size)
		}
		var end int64
		for i := range n {
			end = max(end, int64(le.Uint32(b[4+8*i:]))+int64(le.Uint32(b[8+8*i:])))
		}
		all, err := s.fork(f, base, base+end)
		if err != nil {
			return nil, err
		}
		for i := range n {
			at, size := int64(le.Uint32(b[4+8*i:])), int64(le.Uint32(b[8+8*i:]))
			p, err := inflate(all[at:at+size], min(chunk, f.Size-i*chunk))
			if err != nil {
				return nil, err
			}
			out = append(out, p...)
		}
	default:
		return nil, fmt.Errorf("compression kind %d", f.Kind)
	}
	if int64(len(out)) != f.Size {
		return nil, fmt.Errorf("%d bytes instead of %d", len(out), f.Size)
	}
	return append(out, make([]byte, blocks(f.Size)*block-f.Size)...), nil
}

func be(b []byte) uint32 { return uint32(b[0])<<24 | uint32(b[1])<<16 | uint32(b[2])<<8 | uint32(b[3]) }

// each runs f for 0..n-1 in w goroutines, in order of their start, and stops at the first error.
func each(n, w int, f func(i int) error) error {
	var wg sync.WaitGroup
	var mu sync.Mutex
	var first error
	next := 0
	for range w {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for {
				mu.Lock()
				i := next
				next++
				stop := first != nil
				mu.Unlock()
				if stop || i >= n {
					return
				}
				if err := f(i); err != nil {
					mu.Lock()
					if first == nil {
						first = err
					}
					mu.Unlock()
				}
			}
		}()
	}
	wg.Wait()
	return first
}

// want calls f, from w goroutines, with the data of every block of the row that is asked for (sorted, each once): runs of blocks that
// follow one another.
func (s *source) want(list []uint32, w int, f func(b uint32, data []byte) error) error {
	type job struct {
		file int
		list []uint32
	}
	var jobs []job
	starts := make([]int64, len(s.files))
	for i := range s.files {
		starts[i] = s.files[i].First
	}
	for i := 0; i < len(list); {
		b, j := int64(list[i]), i
		if b >= s.total {
			k, ok := slices.BinarySearch(starts, b)
			if !ok {
				k--
			}
			end := s.files[k].First + blocks(s.files[k].Size)
			for j < len(list) && int64(list[j]) < end {
				j++
			}
			jobs = append(jobs, job{k, list[i:j]})
		} else {
			end := b/256*256 + 256
			for j < len(list) && int64(list[j]) < min(end, s.total) {
				j++
			}
			jobs = append(jobs, job{-1, list[i:j]})
		}
		i = j
	}
	// the opened files in the order of their places on the disks
	place := func(j job) int64 {
		if j.file < 0 {
			return int64(j.list[0])
		}
		f := &s.files[j.file]
		if len(f.Extents) > 0 {
			return s.first[f.Disk] + f.Extents[0].Phys
		}
		return s.first[f.Disk] + f.Inline/block
	}
	slices.SortStableFunc(jobs, func(a, b job) int { return int(place(a) - place(b)) })
	return each(len(jobs), w, func(i int) error {
		j := jobs[i]
		var data []byte
		var first int64
		if j.file >= 0 {
			var err error
			if data, err = s.open(&s.files[j.file]); err != nil {
				return fmt.Errorf("file %d: %w", j.file, err)
			}
			first = s.files[j.file].First
		} else {
			d := len(s.first) - 1
			for int64(j.list[0]) < s.first[d] {
				d--
			}
			first = int64(j.list[0])
			data = make([]byte, (int64(j.list[len(j.list)-1])-first+1)*block)
			if _, err := s.disks[d].ReadAt(data, (first-s.first[d])*block); err != nil {
				return err
			}
		}
		for i := 0; i < len(j.list); {
			k := i + 1
			for k < len(j.list) && j.list[k] == j.list[k-1]+1 {
				k++
			}
			at := (int64(j.list[i]) - first) * block
			if err := f(j.list[i], data[at:at+int64(k-i)*block]); err != nil {
				return err
			}
			i = k
		}
		return nil
	})
}

func (r *Recipe) save(name string) error {
	f, err := os.Create(name)
	if err != nil {
		return err
	}
	z, err := zstd.NewWriter(f, zstd.WithEncoderLevel(zstd.SpeedBestCompression))
	if err != nil {
		return err
	}
	if err = gob.NewEncoder(z).Encode(r); err == nil {
		err = z.Close()
	}
	return joined(err, f.Close())
}

func load(name string) (*Recipe, error) {
	f, err := os.Open(name)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	z, err := zstd.NewReader(f)
	if err != nil {
		return nil, err
	}
	r := new(Recipe)
	return r, gob.NewDecoder(z).Decode(r)
}

func joined(a, b error) error {
	if a != nil {
		return a
	}
	return b
}

func sum(p []byte) [32]byte { return sha256.Sum256(p) }
