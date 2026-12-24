package main

import (
	"archive/zip"
	"fmt"
	"io"
	"net/http"
	"os"
	"strings"
	"sync"
	"time"

	"fromapple/aea"
)

const piece = 8 << 20

// remote is a file on a web server, read by ranges and kept in pieces.
type remote struct {
	url    string
	size   int64
	client *http.Client
	mu     sync.Mutex
	kept   map[int64]*part
	order  []int64
}

type part struct {
	once sync.Once
	data []byte
	err  error
}

func (r *remote) fetch(from, to int64) ([]byte, error) {
	var last error
	for try := range 8 {
		if try > 0 {
			time.Sleep(time.Duration(try) * time.Second)
		}
		req, err := http.NewRequest("GET", r.url, nil)
		if err != nil {
			return nil, err
		}
		req.Header.Set("Range", fmt.Sprintf("bytes=%d-%d", from, to-1))
		resp, err := r.client.Do(req)
		if err != nil {
			last = err
			continue
		}
		data, err := io.ReadAll(resp.Body)
		resp.Body.Close()
		if err == nil && resp.StatusCode == 206 && int64(len(data)) == to-from {
			return data, nil
		}
		last = fmt.Errorf("%s, %d of %d bytes, %v", resp.Status, len(data), to-from, err)
	}
	return nil, last
}

// piece gives a piece of the file, fetched once however many ask for it.
func (r *remote) piece(i int64) *part {
	r.mu.Lock()
	q := r.kept[i]
	if q == nil {
		q = new(part)
		r.kept[i] = q
		r.order = append(r.order, i)
		if len(r.order) > 24 {
			delete(r.kept, r.order[0])
			r.order = r.order[1:]
		}
	}
	r.mu.Unlock()
	q.once.Do(func() { q.data, q.err = r.fetch(i*piece, min((i+1)*piece, r.size)) })
	return q
}

func (r *remote) ReadAt(p []byte, off int64) (int, error) {
	n := 0
	for n < len(p) {
		if off >= r.size {
			return n, io.EOF
		}
		i := off / piece
		r.mu.Lock()
		before := r.kept[i-1] != nil // it is read in a row: have the next ones ready
		for k := i + 1; before && k <= i+6 && k*piece < r.size; k++ {
			if r.kept[k] == nil {
				go r.piece(k)
			}
		}
		r.mu.Unlock()
		q := r.piece(i)
		if q.err != nil {
			return n, q.err
		}
		k := copy(p[n:], q.data[off%piece:])
		n, off = n+k, off+int64(k)
	}
	return n, nil
}

// open gives the restore image: a file, or a web address.
func open(name string) (io.ReaderAt, int64, error) {
	if !strings.HasPrefix(name, "http") {
		f, err := os.Open(name)
		if err != nil {
			return nil, 0, err
		}
		st, err := f.Stat()
		return f, st.Size(), err
	}
	r := &remote{url: name, client: aea.Client, kept: map[int64]*part{}}
	resp, err := r.client.Head(name)
	if err != nil {
		return nil, 0, err
	}
	resp.Body.Close()
	if resp.StatusCode != 200 || resp.ContentLength <= 0 {
		return nil, 0, fmt.Errorf("%s: %s", name, resp.Status)
	}
	r.size = resp.ContentLength
	return r, r.size, nil
}

// disk opens one encrypted disk image of the restore image.
func disk(ipsw io.ReaderAt, size int64, name string, key []byte) (*aea.Archive, error) {
	z, err := zip.NewReader(ipsw, size)
	if err != nil {
		return nil, err
	}
	for _, f := range z.File {
		if f.Name != name {
			continue
		}
		at, err := f.DataOffset()
		if err != nil || f.Method != zip.Store {
			return nil, fmt.Errorf("%s: not a stored entry, %v", name, err)
		}
		return aea.Open(io.NewSectionReader(ipsw, at, int64(f.UncompressedSize64)), int64(f.UncompressedSize64), key, os.Getenv("FROMAPPLE_KEYS"))
	}
	return nil, fmt.Errorf("%s: not in the restore image", name)
}
