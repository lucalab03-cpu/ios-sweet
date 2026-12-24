package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"io"
	"sort"
)

// Just enough of APFS (Apple's "Apple File System Reference") to find every file that is stored compressed, and where: no names, no
// encryption. Used on the computer only, when a recipe is made.

const block = 4096

var le = binary.LittleEndian

type volume struct {
	disk   io.ReaderAt
	omap   int64 // the root of the volume's object map; 0: objects are where their number says
	root   uint64
	fext   uint64 // a sealed volume keeps its extents in a tree of their own
	direct bool
}

type extent struct{ logical, phys, length int64 }

// packed is one file stored compressed: its kind, its size, and where the compressed bytes are.
type packed struct {
	kind    uint32
	size    int64
	inline  int64 // place on the disk of the bytes after decmpfs's header, of a small file
	length  int64
	extents []extent // of the resource fork
}

func read(d io.ReaderAt, b int64) ([]byte, error) {
	p := make([]byte, block)
	_, err := d.ReadAt(p, b*block)
	return p, err
}

type entry struct {
	key, val []byte
	at       int // the value's place in the node
}

// entries takes a node of a B-tree apart.
func entries(n []byte, hashed *bool, keySize, valSize int) (list []entry, level int, err error) {
	flags, count := le.Uint16(n[32:]), int(le.Uint32(n[36:]))
	level = int(le.Uint16(n[34:]))
	*hashed = flags&8 != 0
	table := 56 + int(le.Uint16(n[40:]))
	keys, end := table+int(le.Uint16(n[42:])), len(n)
	if flags&1 != 0 {
		end -= 40
	}
	defer func() {
		if recover() != nil {
			err = fmt.Errorf("a damaged node")
		}
	}()
	for i := range count {
		if flags&4 != 0 { // fixed sizes: the table holds places only
			k, v := keys+int(le.Uint16(n[table+4*i:])), end-int(le.Uint16(n[table+4*i+2:]))
			size := valSize
			if level > 0 {
				size = 8
			}
			list = append(list, entry{n[k : k+keySize], n[v : v+size], v})
			continue
		}
		t := n[table+8*i:]
		k, v := keys+int(le.Uint16(t)), end-int(le.Uint16(t[4:]))
		list = append(list, entry{n[k : k+int(le.Uint16(t[2:]))], n[v : v+int(le.Uint16(t[6:]))], v})
	}
	return
}

// lookup finds the newest place of a virtual object.
func lookup(d io.ReaderAt, root int64, oid uint64) (int64, error) {
	for {
		n, err := read(d, root)
		if err != nil {
			return 0, err
		}
		var h bool
		list, level, err := entries(n, &h, 16, 16)
		if err != nil {
			return 0, err
		}
		i := sort.Search(len(list), func(i int) bool { return le.Uint64(list[i].key) > oid }) - 1
		if i < 0 {
			return 0, fmt.Errorf("object %#x is not in the map", oid)
		}
		if level == 0 {
			if le.Uint64(list[i].key) != oid {
				return 0, fmt.Errorf("object %#x is not in the map", oid)
			}
			return int64(le.Uint64(list[i].val[8:])), nil
		}
		root = int64(le.Uint64(list[i].val))
	}
}

// mount finds the first volume of the disk's newest checkpoint.
func mount(d io.ReaderAt) (*volume, error) {
	head, err := read(d, 0)
	if err != nil {
		return nil, err
	}
	if !bytes.Equal(head[32:36], []byte("NXSB")) || le.Uint32(head[36:]) != block {
		return nil, fmt.Errorf("no APFS here")
	}
	base := int64(le.Uint64(head[112:]))
	for i := range int64(le.Uint32(head[104:]) & 0x7fffffff) {
		b, err := read(d, base+i)
		if err != nil {
			return nil, err
		}
		if bytes.Equal(b[32:36], []byte("NXSB")) && le.Uint64(b[16:]) > le.Uint64(head[16:]) {
			head = b
		}
	}
	tree := func(omap uint64) (int64, error) {
		b, err := read(d, int64(omap))
		return int64(le.Uint64(b[48:])), err
	}
	top, err := tree(le.Uint64(head[160:]))
	if err != nil {
		return nil, err
	}
	at, err := lookup(d, top, le.Uint64(head[184:]))
	if err != nil {
		return nil, err
	}
	s, err := read(d, at)
	if err != nil {
		return nil, err
	}
	if !bytes.Equal(s[32:36], []byte("APSB")) {
		return nil, fmt.Errorf("no volume where its number says")
	}
	v := &volume{disk: d, root: le.Uint64(s[136:]), direct: le.Uint32(s[116:])&0x40000000 != 0, fext: le.Uint64(s[1032:])}
	v.omap, err = tree(le.Uint64(s[128:]))
	return v, err
}

// walk calls f with every entry of the leaves in order; node is the leaf's place on the disk.
func (v *volume) walk(root uint64, direct bool, keySize, valSize int, f func(e entry, node int64) error) error {
	return v.descend(root, root, direct, keySize, valSize, f)
}

func (v *volume) descend(root, oid uint64, direct bool, keySize, valSize int, f func(e entry, node int64) error) error {
	at := int64(oid)
	if !direct {
		var err error
		if at, err = lookup(v.disk, v.omap, oid); err != nil {
			return err
		}
	}
	n, err := read(v.disk, at)
	if err != nil {
		return err
	}
	var hashed bool
	list, level, err := entries(n, &hashed, keySize, valSize)
	if err != nil {
		return err
	}
	for _, e := range list {
		if level == 0 {
			err = f(e, at)
		} else {
			child := le.Uint64(e.val)
			if hashed { // counted from the root
				child += root
			}
			err = v.descend(root, child, direct, keySize, valSize, f)
		}
		if err != nil {
			return err
		}
	}
	return nil
}

// compressed lists the files stored compressed.
func (v *volume) compressed() ([]packed, error) {
	const mask = 1<<60 - 1
	type found struct {
		packed
		fork, header uint64 // the streams of the resource fork and of a decmpfs too long for its attribute
	}
	files, forks := map[uint64]*found{}, map[uint64][]extent{}
	var order []uint64
	get := func(id uint64) *found {
		if files[id] == nil {
			files[id] = &found{}
			order = append(order, id)
		}
		return files[id]
	}
	err := v.walk(v.root, v.direct, 0, 0, func(e entry, node int64) error {
		id := le.Uint64(e.key) & mask
		switch le.Uint64(e.key) >> 60 {
		case 4: // an extended attribute
			name := string(bytes.TrimRight(e.key[10:], "\x00"))
			flags, data := le.Uint16(e.val), e.val[4:]
			if name == "com.apple.decmpfs" {
				f := get(id)
				if flags&1 != 0 {
					f.header, f.length = le.Uint64(data), int64(le.Uint64(data[8:]))-16
					forks[f.header] = nil
					return nil
				}
				f.kind, f.size = le.Uint32(data[4:]), int64(le.Uint64(data[8:]))
				f.inline, f.length = node*block+int64(e.at)+4+16, int64(len(data)-16)
			}
			if name == "com.apple.ResourceFork" && flags&1 != 0 {
				f := get(id)
				f.fork = le.Uint64(data)
				forks[f.fork] = nil
			}
		case 8: // an extent
			forks[id] = append(forks[id], extent{int64(le.Uint64(e.key[8:])), int64(le.Uint64(e.val[8:])), int64(le.Uint64(e.val) & (1<<56 - 1))})
		}
		return nil
	})
	if err != nil {
		return nil, err
	}
	if v.fext != 0 {
		err = v.walk(v.fext, true, 16, 16, func(e entry, _ int64) error {
			id := le.Uint64(e.key)
			if _, wanted := forks[id]; wanted {
				forks[id] = append(forks[id], extent{int64(le.Uint64(e.key[8:])), int64(le.Uint64(e.val[8:])), int64(le.Uint64(e.val) & (1<<56 - 1))})
			}
			return nil
		})
		if err != nil {
			return nil, err
		}
	}
	var out []packed
	for _, id := range order {
		f := files[id]
		f.extents = forks[f.fork]
		if f.header != 0 {
			e := forks[f.header]
			if len(e) == 0 || e[0].logical != 0 || e[0].length < f.length+16 {
				return nil, fmt.Errorf("file %d: a decmpfs in %d pieces", id, len(e))
			}
			b, err := read(v.disk, e[0].phys)
			if err != nil {
				return nil, err
			}
			f.kind, f.size, f.inline = le.Uint32(b[4:]), int64(le.Uint64(b[8:])), e[0].phys*block+16
		}
		if f.kind == 0 {
			continue
		}
		out = append(out, f.packed)
	}
	return out, nil
}
