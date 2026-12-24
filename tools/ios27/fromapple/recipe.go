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

	"github.com/blacktop/lzfse-cgo"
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

// Patches: block To[i] of the volume has Count[i] words that differ from where it is copied from; their places and their values.
type Patches struct {
	To    []uint32
	Count []uint16
	Index []uint16
	Word  []uint32
	first []int // where each block's words begin
}

type Literal struct {
	To   uint32
	Data []byte
}

// Recipe is the first thing in a recipe's file (zstd, gob); the patches follow, then the literals till its end, each on its own.
type Recipe struct {
	Blocks int64
	Names  []string
	Keys   [][]byte
	Files  []File
	Runs   []Run
	Sums   map[uint32][32]byte // of the blocks written, per piece of 1024, one after the other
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

const several = 256 // chunks opened at once, 16 MiB

// open gives the blocks of file f, opened: those of its part i, or all of a file kept beside its name.
func (s *source) open(f *File, i int64) ([]byte, error) {
	size := f.Size
	var out []byte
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
	case 4, 14: // chunks of 64 KiB in the resource fork
		n := (f.Size + chunk - 1) / chunk
		first, last := i*several, min(n, (i+1)*several)
		size = min(f.Size, last*chunk) - first*chunk
		places := make([][2]int64, last-first) // of each chunk in the fork
		var from, to int64
		if f.Kind == 4 { // zlib: how many, then place and size of each
			head, err := s.fork(f, 0, 16)
			if err != nil {
				return nil, err
			}
			base := int64(be(head)) + 4
			b, err := s.fork(f, base, base+4+n*8)
			if err != nil {
				return nil, err
			}
			if int64(le.Uint32(b)) != n {
				return nil, fmt.Errorf("%d chunks for %d bytes", le.Uint32(b), f.Size)
			}
			for k := range places {
				e := b[4+8*(first+int64(k)):]
				places[k] = [2]int64{base + int64(le.Uint32(e)), base + int64(le.Uint32(e)) + int64(le.Uint32(e[4:]))}
			}
		} else { // LZBITMAP: where each begins, then where the last one ends
			b, err := s.fork(f, first*4, last*4+4)
			if err != nil {
				return nil, err
			}
			for k := range places {
				places[k] = [2]int64{int64(le.Uint32(b[4*k:])), int64(le.Uint32(b[4*k+4:]))}
			}
		}
		from, to = places[0][0], places[0][1]
		for _, x := range places {
			if x[1] < x[0] || x[1]-x[0] > chunk+1 {
				return nil, fmt.Errorf("a chunk from %d to %d", x[0], x[1])
			}
			from, to = min(from, x[0]), max(to, x[1])
		}
		all, err := s.fork(f, from, to)
		if err != nil {
			return nil, err
		}
		for k, x := range places {
			in, want := all[x[0]-from:x[1]-from], min(chunk, size-int64(k)*chunk)
			var p []byte
			if f.Kind == 4 {
				p, err = inflate(in, want)
			} else {
				p, err = unbitmap(in, want)
			}
			if err != nil {
				return nil, err
			}
			out = append(out, p...)
		}
	default:
		return nil, fmt.Errorf("compression kind %d", f.Kind)
	}
	if int64(len(out)) != size {
		return nil, fmt.Errorf("%d bytes instead of %d", len(out), size)
	}
	return append(out, make([]byte, blocks(size)*block-size)...), nil
}

func unbitmap(in []byte, size int64) ([]byte, error) {
	if len(in) > 0 && in[0] == 0xff { // stored as it is
		return in[1:], nil
	}
	out := make([]byte, size)
	if len(in) == 0 || size == 0 {
		return nil, fmt.Errorf("an empty chunk")
	}
	if status, n := lzfse.LzBitMapDecompressLen(in, out); status != 0 || int64(n) != size {
		return nil, fmt.Errorf("LZBITMAP: status %d, %d bytes of %d", status, n, size)
	}
	return out, nil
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
	const pieces = several * chunk / block // blocks of a compressed file's part
	type job struct {
		file int
		part int64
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
			x, at := &s.files[k], int64(0)
			end := x.First + blocks(x.Size)
			if len(x.Extents) > 0 {
				at = (b - x.First) / pieces
				end = min(end, x.First+(at+1)*pieces)
			}
			for j < len(list) && int64(list[j]) < end {
				j++
			}
			jobs = append(jobs, job{k, at, list[i:j]})
		} else {
			end := b/256*256 + 256
			for j < len(list) && int64(list[j]) < min(end, s.total) {
				j++
			}
			jobs = append(jobs, job{-1, 0, list[i:j]})
		}
		i = j
	}
	// the opened files in the order of their places on the disks
	place := func(j job) int64 {
		if j.file < 0 {
			return int64(j.list[0])
		}
		f := &s.files[j.file]
		if len(f.Extents) > 0 { // the parts of one file: about where they are
			return s.first[f.Disk] + f.Extents[0].Phys + j.part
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
			if data, err = s.open(&s.files[j.file], j.part); err != nil {
				return fmt.Errorf("file %d: %w", j.file, err)
			}
			first = s.files[j.file].First + j.part*pieces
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

func (r *Recipe) save(name string, p *Patches, literals []uint32, image io.ReaderAt) error {
	f, err := os.Create(name)
	if err != nil {
		return err
	}
	z, err := zstd.NewWriter(f, zstd.WithEncoderLevel(zstd.SpeedBetterCompression), zstd.WithWindowSize(64<<20))
	if err != nil {
		return err
	}
	g := gob.NewEncoder(z)
	err = joined(g.Encode(r), g.Encode(p))
	for i := 0; i < len(literals) && err == nil; {
		k := i + 1
		for k < len(literals) && literals[k] == literals[k-1]+1 && k-i < 1024 {
			k++
		}
		data := make([]byte, (k-i)*block)
		if _, err = image.ReadAt(data, int64(literals[i])*block); err == nil {
			err = g.Encode(Literal{literals[i], data})
		}
		i = k
	}
	return joined(joined(err, z.Close()), f.Close())
}

// load gives the recipe, its patches and a function for one literal after the other, nil at the end.
func load(name string) (*Recipe, *Patches, func() (*Literal, error), error) {
	f, err := os.Open(name)
	if err != nil {
		return nil, nil, nil, err
	}
	z, err := zstd.NewReader(f, zstd.WithDecoderMaxWindow(64<<20), zstd.WithDecoderConcurrency(1))
	if err != nil {
		return nil, nil, nil, err
	}
	g := gob.NewDecoder(z)
	r, p := new(Recipe), new(Patches)
	if err = joined(g.Decode(r), g.Decode(p)); err != nil {
		return nil, nil, nil, fmt.Errorf("%s: %w", name, err)
	}
	n := 0
	for _, c := range p.Count {
		p.first, n = append(p.first, n), n+int(c)
	}
	return r, p, func() (*Literal, error) {
		x := new(Literal)
		if err := g.Decode(x); err == io.EOF {
			return nil, f.Close()
		} else if err != nil {
			return nil, err
		}
		return x, nil
	}, nil
}

func joined(a, b error) error {
	if a != nil {
		return a
	}
	return b
}

func sum(p []byte) [32]byte { return sha256.Sum256(p) }
