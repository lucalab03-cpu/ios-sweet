package main

import (
	"bytes"
	"errors"
	"fmt"
	"math/rand"
	"os"
	"os/exec"
	"slices"
	"sync/atomic"
	"testing"
)

func TestMissing(t *testing.T) {
	runs := []Run{{To: 1000, From: 5000, Count: 3000}, {To: 4096, From: 100, Count: 10}, {To: 4106, From: 110, Count: 4}}
	left := missing(runs, func(piece uint32) bool { return piece == 1 || piece == 4 })
	want := []Run{{1000, 5000, 24}, {2048, 6048, 1952}}
	if !slices.Equal(left, want) {
		t.Fatalf("%v instead of %v", left, want)
	}
	if left := missing(runs, func(uint32) bool { return false }); !slices.Equal(left, []Run{{1000, 5000, 3000}, {4096, 100, 14}}) {
		t.Fatalf("nothing right: %v", left)
	}
	if left := missing(runs, func(uint32) bool { return true }); left != nil {
		t.Fatalf("all right: %v", left)
	}
}

// counted is a disk that notes what is read of it, and gives nothing any more after so many bytes.
type counted struct {
	*bytes.Reader
	read, stop int64
}

func (c *counted) ReadAt(p []byte, off int64) (int, error) {
	if n := atomic.AddInt64(&c.read, int64(len(p))); c.stop > 0 && n > c.stop {
		return 0, errors.New("the line is gone")
	}
	return c.Reader.ReadAt(p, off)
}

// A volume made of a disk's blocks, broken off half-way, gone on with, and then damaged in one place.
func TestFollowGoesOn(t *testing.T) {
	if _, err := exec.LookPath("mkfs.hfsplus"); err != nil {
		t.Skip("no mkfs.hfsplus")
	}
	dir := t.TempDir()
	root, volume, name, made := dir+"/root", dir+"/volume", dir+"/recipe", dir+"/made"
	random := rand.New(rand.NewSource(1))
	var disk []byte
	os.Mkdir(root, 0o755)
	for i := range 6 {
		data := make([]byte, 9<<20+i*5000)
		random.Read(data)
		if err := os.WriteFile(fmt.Sprint(root, "/file", i), data, 0o644); err != nil {
			t.Fatal(err)
		}
		copy(data[3<<20+100:], "changed afterwards") // the volume's file differs from the disk's in one block
		data = append(data, make([]byte, (block-len(data)%block)%block)...)
		disk = append(data, disk...)
	}
	if out, err := exec.Command("python3", "../mkhfs.py", root, volume, "--size", "128").CombinedOutput(); err != nil {
		t.Fatalf("mkhfs: %v %s", err, out)
	}
	image, err := os.Open(volume)
	if err != nil {
		t.Fatal(err)
	}
	from := func(stop int64) (*source, *counted) {
		c := &counted{Reader: bytes.NewReader(disk), stop: stop}
		s := new(source)
		s.add(c, int64(len(disk)))
		return s, c
	}
	s, _ := from(0)
	if err := makeRecipe(image, s, []string{"disk"}, name); err != nil {
		t.Fatal(err)
	}
	follow := func(stop int64) (int64, error) {
		r, p, literal, err := load(name)
		if err != nil {
			t.Fatal(err)
		}
		out, err := os.OpenFile(made, os.O_RDWR|os.O_CREATE, 0o600)
		if err != nil {
			t.Fatal(err)
		}
		defer out.Close()
		s, c := from(stop)
		err = r.follow(s, p, literal, out)
		return c.read, err
	}
	same := func() {
		t.Helper()
		a, _ := os.Open(made)
		list, _, err := used(image)
		if err != nil {
			t.Fatal(err)
		}
		x, y := make([]byte, block), make([]byte, block)
		for _, b := range list {
			image.ReadAt(x, int64(b)*block)
			if a.ReadAt(y, int64(b)*block); !bytes.Equal(x, y) {
				t.Fatalf("block %d differs", b)
			}
		}
	}
	if _, err := follow(30 << 20); err == nil {
		t.Fatal("no word of the line that went")
	}
	n, err := follow(0)
	if err != nil {
		t.Fatal(err)
	}
	if n > 45<<20 {
		t.Errorf("%d MiB read again after 30 of 54 were there", n>>20)
	}
	t.Logf("gone on with %d MiB of %d", n>>20, len(disk)>>20)
	same()
	out, _ := os.OpenFile(made, os.O_RDWR, 0)
	list, _, _ := used(image)
	out.WriteAt([]byte("damage"), int64(list[len(list)/2])*block+77)
	out.Close()
	if n, err = follow(0); err != nil || n == 0 || n > 12<<20 {
		t.Fatalf("damage: %d MiB read, %v", n>>20, err)
	}
	same()
	if n, err = follow(0); err != nil || n != 0 {
		t.Fatalf("all there: %d bytes read, %v", n, err)
	}
}
