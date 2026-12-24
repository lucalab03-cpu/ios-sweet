package main

import (
	"fmt"
	"io"
	"os"
	"runtime"
	"strconv"

	"fromapple/aea"
)

func workers() int { return runtime.NumCPU() }

func sources(name string, disks []string, keys [][]byte) *source {
	r, size, err := open(name)
	check(err)
	s := new(source)
	for i, n := range disks {
		var key []byte
		if keys != nil {
			key = keys[i]
		}
		a, err := disk(r, size, n, key)
		check(err)
		s.keys = append(s.keys, a.Key)
		fmt.Printf("%s: %v\n", n, a)
		s.add(a, a.Size())
	}
	return s
}

func check(err error) {
	if err != nil {
		fmt.Fprintln(os.Stderr, "fromapple:", err)
		os.Exit(1)
	}
}

func main() {
	aea.Client = client()
	switch os.Args[1] {
	case "probe":
		r, size, err := open(os.Args[2])
		check(err)
		for _, n := range os.Args[3:] {
			a, err := disk(r, size, n, nil)
			check(err)
			b := make([]byte, 4096)
			_, err = a.ReadAt(b, 0)
			check(err)
			e := make([]byte, 512)
			_, err = a.ReadAt(e, a.Size()-512)
			check(err)
			fmt.Printf("%s: %v\nhead %x\ntail %x\n", n, a, b[:64], e[:64])
		}
	case "files":
		r, size, err := open(os.Args[2])
		check(err)
		for _, n := range os.Args[3:] {
			a, err := disk(r, size, n, nil)
			check(err)
			v, err := mount(a)
			check(err)
			fmt.Printf("%+v\n", *v)
			list, err := v.compressed()
			check(err)
			count, bytes := map[uint32]int{}, map[uint32]int64{}
			for _, f := range list {
				count[f.kind]++
				bytes[f.kind] += f.size
			}
			fmt.Println(n, len(list), count, bytes)
		}
	case "make": // IPSW IMAGE OFFSET RECIPE DISK...
		s := sources(os.Args[2], os.Args[6:], nil)
		next := s.total
		for i, d := range s.disks {
			v, err := mount(d)
			check(err)
			list, err := v.compressed()
			check(err)
			for _, f := range list {
				g := File{Disk: i, Kind: f.kind, Size: f.size, Inline: f.inline, Length: f.length, First: next}
				for _, e := range f.extents {
					g.Extents = append(g.Extents, extentG{e.logical, e.phys, e.length})
				}
				if f.size > 0 {
					s.files = append(s.files, g)
					next += blocks(f.size)
				}
			}
		}
		f, err := os.Open(os.Args[3])
		check(err)
		at, err := strconv.ParseInt(os.Args[4], 0, 64)
		check(err)
		check(makeRecipe(io.NewSectionReader(f, at, 1<<62-at), s, os.Args[6:], os.Args[5]))
	case "follow": // IPSW RECIPE OUT
		r, p, literal, err := load(os.Args[3])
		check(err)
		s := sources(os.Args[2], r.Names, r.Keys)
		f, err := os.OpenFile(os.Args[4], os.O_RDWR|os.O_CREATE, 0o600)
		check(err)
		check(r.follow(s, p, literal, f))
		check(f.Close())
	case "list": // RECIPE: what is in it as it is, and what is changed
		_, p, literal, err := load(os.Args[2])
		check(err)
		for i, b := range p.To {
			fmt.Println("changed", b, p.Count[i])
		}
		for {
			x, err := literal()
			check(err)
			if x == nil {
				break
			}
			fmt.Println("literal", x.To, len(x.Data)/block)
		}
	}
}
