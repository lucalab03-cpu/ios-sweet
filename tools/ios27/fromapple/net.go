package main

import (
	"context"
	"net"
	"net/http"
	"os"
)

// client works on Android too, whose programs ask a service of its own for names and certificates.
func client() *http.Client {
	t := &http.Transport{Proxy: http.ProxyFromEnvironment, MaxIdleConnsPerHost: 16}
	if _, err := os.Stat("/system/bin/app_process"); err == nil {
		if os.Getenv("SSL_CERT_DIR") == "" {
			os.Setenv("SSL_CERT_DIR", "/apex/com.android.conscrypt/cacerts:/system/etc/security/cacerts")
		}
		names := &net.Resolver{PreferGo: true, Dial: func(ctx context.Context, network, _ string) (c net.Conn, err error) {
			for _, server := range []string{"1.1.1.1:53", "8.8.8.8:53"} {
				if c, err = new(net.Dialer).DialContext(ctx, network, server); err == nil {
					return
				}
			}
			return
		}}
		t.DialContext = (&net.Dialer{Resolver: names}).DialContext
	}
	return &http.Client{Transport: t}
}
