package main

import (
	"encoding/binary"
	"fmt"
	"hash/maphash"
	"io"
	"os"
	"slices"
	"sync"
	"time"
)

// used lists the blocks that the HFS+ volume's own map calls used.
func used(image io.ReaderAt) (list []uint32, total int64, err error) {
	h := make([]byte, 512)
	if _, err = image.ReadAt(h, 1024); err != nil {
		return
	}
	if s := string(h[:2]); s != "H+" && s != "HX" || binary.BigEndian.Uint32(h[40:]) != block {
		return nil, 0, fmt.Errorf("not an HFS+ volume of 4 KiB blocks")
	}
	total = int64(binary.BigEndian.Uint32(h[44:]))
	var bits []byte
	for i := range 8 {
		a, n := int64(binary.BigEndian.Uint32(h[128+8*i:])), int64(binary.BigEndian.Uint32(h[132+8*i:]))
		p := make([]byte, n*block)
		if _, err = image.ReadAt(p, a*block); err != nil {
			return
		}
		bits = append(bits, p...)
	}
	for b := range total {
		if bits[b/8]>>(7-b%8)&1 != 0 {
			list = append(list, uint32(b))
		}
	}
	return
}

var seed = maphash.MakeSeed()

const changes = 512 // words at most in a block that is still called a changed one

func diff(old, now []byte) (index []uint16, word []uint32) {
	for i := 0; i < block; i += 4 {
		if w := le.Uint32(now[i:]); w != le.Uint32(old[i:]) {
			index, word = append(index, uint16(i/4)), append(word, w)
		}
	}
	return
}

func makeRecipe(image io.ReaderAt, s *source, names []string, name string) error {
	type patch struct {
		to    uint32
		index []uint16
		word  []uint32
	}
	var patches []patch
	start := time.Now()
	say := func(f string, a ...any) {
		fmt.Printf("%4.0f s  "+f+"\n", append([]any{time.Since(start).Seconds()}, a...)...)
	}
	list, total, err := used(image)
	if err != nil {
		return err
	}
	say("%d blocks in use of %d", len(list), total)
	r := &Recipe{Blocks: total, Names: names, Keys: s.keys, Files: s.files, Sums: map[uint32][32]byte{}}
	zero := maphash.Bytes(seed, make([]byte, block))

	// the volume's blocks, and which are asked for
	hash := make([]uint64, len(list))
	err = each((len(list)+255)/256, 4, func(i int) error {
		p := make([]byte, block)
		for k := i * 256; k < min(len(list), i*256+256); k++ {
			if _, err := image.ReadAt(p, int64(list[k])*block); err != nil {
				return err
			}
			hash[k] = maphash.Bytes(seed, p)
		}
		return nil
	})
	if err != nil {
		return err
	}
	asked := make(map[uint64]uint32, len(list)) // to the block of the sources that has the same
	for _, h := range hash {
		asked[h] = zeros
	}
	say("the volume is read: %d different blocks", len(asked))

	// every block of the sources
	last := s.total
	if n := len(s.files); n > 0 {
		last = s.files[n-1].First + blocks(s.files[n-1].Size)
	}
	all := make([]uint32, last)
	for i := range all {
		all[i] = uint32(i)
	}
	var mu sync.Mutex
	err = s.want(all, 4, func(b uint32, data []byte) error {
		h := make([]uint64, len(data)/block)
		for i := range h {
			h[i] = maphash.Bytes(seed, data[i*block:(i+1)*block])
		}
		mu.Lock()
		for i, x := range h {
			if was, ok := asked[x]; ok && b+uint32(i) < was { // the lowest, so that it is the same each time
				asked[x] = b + uint32(i)
			}
		}
		mu.Unlock()
		return nil
	})
	if err != nil {
		return err
	}
	say("the sources are read: %d blocks", last)

	// a run goes on where the one before it stopped, if the blocks are the same there
	from, exact := make([]uint32, len(list)), make([]bool, len(list))
	for i, h := range hash {
		from[i] = asked[h]
		exact[i] = h == zero || from[i] != zeros
		if h == zero {
			from[i] = zeros
		}
	}

	// the others: what follows the block before, or comes before the one after
	verify := func(guess func(i int) uint32) (int, error) {
		type try struct {
			from uint32
			i    int
		}
		var tries []try
		for i := range list {
			if !exact[i] {
				if g := guess(i); g != zeros && int64(g) < last {
					tries = append(tries, try{g, i})
				}
			}
		}
		slices.SortFunc(tries, func(a, b try) int { return int(int64(a.from) - int64(b.from)) })
		var ask []uint32
		for _, t := range tries {
			ask = append(ask, t.from)
		}
		ask = slices.Compact(ask)
		good := 0
		err := s.want(ask, 4, func(b uint32, data []byte) error {
			end := b + uint32(len(data)/block)
			k, _ := slices.BinarySearchFunc(tries, b, func(t try, b uint32) int { return int(int64(t.from) - int64(b)) })
			now := make([]byte, block)
			for ; k < len(tries) && tries[k].from < end; k++ {
				t := tries[k]
				if _, err := image.ReadAt(now, int64(list[t.i])*block); err != nil {
					return err
				}
				index, word := diff(data[int(t.from-b)*block:], now)
				if len(index) <= changes {
					mu.Lock()
					from[t.i], exact[t.i] = t.from, true
					if len(index) > 0 {
						patches = append(patches, patch{list[t.i], index, word})
					}
					good++
					mu.Unlock()
				}
			}
			return nil
		})
		return good, err
	}
	for round := range 3 {
		ahead := make([]uint32, len(list))
		var g uint32 = zeros
		if round%2 == 0 {
			for i := range list {
				if exact[i] && from[i] != zeros {
					g = from[i]
				} else if g != zeros {
					g++
				}
				if i > 0 && list[i] != list[i-1]+1 && !(exact[i] && from[i] != zeros) {
					g = zeros
				}
				ahead[i] = g
			}
		} else {
			for i := len(list) - 1; i >= 0; i-- {
				if exact[i] && from[i] != zeros {
					g = from[i]
				} else if g != zeros {
					if g == 0 || i+1 < len(list) && list[i+1] != list[i]+1 {
						g = zeros
					} else {
						g--
					}
				}
				ahead[i] = g
			}
		}
		n, err := verify(func(i int) uint32 { return ahead[i] })
		if err != nil {
			return err
		}
		say("%d changed blocks found", n)
	}

	var literals []uint32
	for i, b := range list {
		if !exact[i] {
			literals = append(literals, b)
			continue
		}
		if n := len(r.Runs); n > 0 {
			q := &r.Runs[n-1]
			if q.To+q.Count == b && (from[i] == zeros && q.From == zeros || from[i] != zeros && q.From != zeros && q.From+q.Count == from[i]) {
				q.Count++
				continue
			}
		}
		r.Runs = append(r.Runs, Run{b, from[i], 1})
	}
	slices.SortFunc(patches, func(a, b patch) int { return int(int64(a.to) - int64(b.to)) })
	p := new(Patches)
	for _, x := range patches {
		p.To, p.Count = append(p.To, x.to), append(p.Count, uint16(len(x.index)))
		p.Index, p.Word = append(p.Index, x.index...), append(p.Word, x.word...)
	}
	patches = nil
	say("%d runs, %d changed blocks with %d words, %.1f MB in none of the sources", len(r.Runs), len(p.To), len(p.Word), float64(len(literals))*block/1e6)

	// only the files that are used go into the recipe
	r.Files = nil
	wanted := map[int]bool{}
	starts := make([]int64, len(s.files))
	for i := range s.files {
		starts[i] = s.files[i].First
	}
	for _, x := range r.Runs {
		if x.From == zeros {
			continue
		}
		for b := max(int64(x.From), s.total); b < int64(x.From)+int64(x.Count); {
			k, ok := slices.BinarySearch(starts, b)
			if !ok {
				k--
			}
			wanted[k] = true
			b = s.files[k].First + blocks(s.files[k].Size)
		}
	}
	for i := range s.files {
		if wanted[i] {
			r.Files = append(r.Files, s.files[i])
		}
	}
	if r.Sums, err = addUp(image, list); err != nil {
		return err
	}
	say("%d of %d compressed files used", len(r.Files), len(s.files))
	err = r.save(name, p, literals, image)
	say("written")
	return err
}

// addUp makes the sums of the blocks in the list, per piece of the volume.
func addUp(image io.ReaderAt, list []uint32) (map[uint32][32]byte, error) {
	var pieces [][]uint32
	for i := 0; i < len(list); {
		j := i
		for j < len(list) && list[j]/stride == list[i]/stride {
			j++
		}
		pieces, i = append(pieces, list[i:j]), j
	}
	sums, mu := make(map[uint32][32]byte, len(pieces)), sync.Mutex{}
	err := each(len(pieces), 4, func(i int) error {
		data := make([]byte, len(pieces[i])*block)
		for k := 0; k < len(pieces[i]); {
			n := k + 1
			for n < len(pieces[i]) && pieces[i][n] == pieces[i][n-1]+1 {
				n++
			}
			if _, err := image.ReadAt(data[k*block:n*block], int64(pieces[i][k])*block); err != nil {
				return err
			}
			k = n
		}
		x := sum(data)
		mu.Lock()
		sums[pieces[i][0]/stride] = x
		mu.Unlock()
		return nil
	})
	return sums, err
}

// missing cuts out of the runs what belongs to pieces of the volume that are right already.
func missing(runs []Run, right func(piece uint32) bool) (left []Run) {
	for _, x := range runs {
		for x.Count > 0 {
			n := min(x.Count, stride-x.To%stride)
			if !right(x.To / stride) {
				if k := len(left); k > 0 && left[k-1].To+left[k-1].Count == x.To && left[k-1].From+left[k-1].Count == x.From {
					left[k-1].Count += n
				} else {
					left = append(left, Run{x.To, x.From, n})
				}
			}
			x = Run{x.To + n, x.From + n, x.Count - n}
		}
	}
	return
}

// follow makes the volume's file from a recipe and the sources. A file that an earlier run did not finish is gone on with.
func (r *Recipe) follow(s *source, p *Patches, literal func() (*Literal, error), out *os.File) error {
	start := time.Now()
	s.files = r.Files
	st, err := out.Stat()
	if err != nil {
		return err
	}
	begun := st.Size() == r.Blocks*block // a run before this one was broken off
	if err := out.Truncate(r.Blocks * block); err != nil {
		return err
	}
	// what is in none of the sources, and zeros written out where the file might have held something
	var list []uint32
	for {
		x, err := literal()
		if err != nil {
			return err
		}
		if x == nil {
			break
		}
		if _, err := out.WriteAt(x.Data, int64(x.To)*block); err != nil {
			return err
		}
		for i := range uint32(len(x.Data) / block) {
			list = append(list, x.To+i)
		}
	}
	none := make([]byte, 1<<20)
	for _, x := range r.Runs {
		for i := uint32(0); x.From == zeros && i < x.Count; i += 256 {
			if _, err := out.WriteAt(none[:min(256, x.Count-i)*block], int64(x.To+i)*block); err != nil {
				return err
			}
		}
		for i := range x.Count {
			list = append(list, x.To+i)
		}
	}
	slices.Sort(list)
	runs := slices.Clone(r.Runs)
	runs = slices.DeleteFunc(runs, func(x Run) bool { return x.From == zeros })
	if begun {
		fmt.Println("the file was begun before: looking for what is right in it")
		sums, err := addUp(out, list)
		if err != nil {
			return err
		}
		runs = missing(runs, func(piece uint32) bool { return sums[piece] == r.Sums[piece] })
	}
	slices.SortFunc(runs, func(a, b Run) int { return int(int64(a.From) - int64(b.From)) })
	var ask []uint32
	var todo, done int64
	reach := make([]uint32, len(runs)) // how far a run or one before it goes
	for k, x := range runs {
		for i := range x.Count {
			ask = append(ask, x.From+i)
		}
		todo += int64(x.Count)
		if reach[k] = x.From + x.Count; k > 0 {
			reach[k] = max(reach[k], reach[k-1])
		}
	}
	slices.Sort(ask)
	ask = slices.Compact(ask)
	patch := func(to uint32, data []byte) []byte {
		k, _ := slices.BinarySearch(p.To, to)
		copied := false
		for ; k < len(p.To) && int(p.To[k]-to) < len(data)/block; k++ {
			if !copied {
				data, copied = append([]byte(nil), data...), true
			}
			b := data[int(p.To[k]-to)*block:]
			for i := p.first[k]; i < p.first[k]+int(p.Count[k]); i++ {
				le.PutUint32(b[4*int(p.Index[i]):], p.Word[i])
			}
		}
		return data
	}
	var mu sync.Mutex
	var told time.Time
	err = s.want(ask, workers(), func(b uint32, data []byte) error {
		n := uint32(len(data) / block)
		k, _ := slices.BinarySearch(reach, b+1)
		for ; k < len(runs) && runs[k].From < b+n; k++ {
			x := runs[k]
			a, e := max(b, x.From), min(b+n, x.From+x.Count)
			if a >= e {
				continue
			}
			to := x.To + a - x.From
			if _, err := out.WriteAt(patch(to, data[(a-b)*block:(e-b)*block]), int64(to)*block); err != nil {
				return err
			}
			mu.Lock()
			done += int64(e - a)
			if time.Since(told) > 5*time.Second {
				told = time.Now()
				fmt.Printf("%3d %%  %5d of %d MiB, %.0f s\n", 100*done/todo, done>>8, todo>>8, time.Since(start).Seconds())
			}
			mu.Unlock()
		}
		return nil
	})
	if err != nil {
		return err
	}
	if err := out.Sync(); err != nil {
		return err
	}
	list, total, err := used(out)
	if err != nil {
		return fmt.Errorf("%w (start it again: what is right is kept)", err)
	}
	if total != r.Blocks {
		return fmt.Errorf("the volume has %d blocks instead of %d", total, r.Blocks)
	}
	fmt.Println("checking")
	sums, err := addUp(out, list)
	if err != nil {
		return err
	}
	wrong := 0
	for k, x := range r.Sums {
		if sums[k] != x {
			wrong++
		}
	}
	if wrong > 0 || len(sums) != len(r.Sums) {
		return fmt.Errorf("%d of %d pieces are wrong (start it again: only they are fetched)", wrong, len(r.Sums))
	}
	fmt.Printf("done and checked: %d MiB in %.0f s\n", len(list)>>8, time.Since(start).Seconds())
	return nil
}
