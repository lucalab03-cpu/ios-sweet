package main

import (
	"archive/zip"
	"context"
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

const quiet = 20 * time.Second // a connection that gives nothing for this long is given up

// get asks for a part of the file once.
func (r *remote) get(from, to int64) ([]byte, error) {
	ctx, stop := context.WithCancel(context.Background())
	defer stop()
	watch := time.AfterFunc(quiet, stop)
	defer watch.Stop()
	req, err := http.NewRequestWithContext(ctx, "GET", r.url, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("Range", fmt.Sprintf("bytes=%d-%d", from, to-1))
	resp, err := r.client.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 206 {
		return nil, fmt.Errorf("%s", resp.Status)
	}
	data := make([]byte, to-from)
	for n := 0; n < len(data); {
		k, err := resp.Body.Read(data[n:])
		if n += k; k > 0 {
			watch.Reset(quiet)
		}
		if err != nil && n < len(data) {
			return nil, fmt.Errorf("%d of %d bytes: %w", n, len(data), err)
		}
	}
	return data, nil
}

// fetch is get again and again: a phone's connection comes and goes.
func (r *remote) fetch(from, to int64) (data []byte, err error) {
	for try := range 20 {
		if data, err = r.get(from, to); err == nil {
			return
		}
		fmt.Fprintf(os.Stderr, "at %d MiB: %v; again\n", from>>20, err)
		time.Sleep(time.Duration(min(try+1, 15)) * time.Second)
	}
	return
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
	ctx, stop := context.WithTimeout(context.Background(), quiet)
	defer stop()
	req, err := http.NewRequestWithContext(ctx, "HEAD", name, nil)
	if err != nil {
		return nil, 0, err
	}
	resp, err := r.client.Do(req)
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
