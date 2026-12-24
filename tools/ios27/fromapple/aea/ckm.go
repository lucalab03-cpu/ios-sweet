package aea

import (
	"crypto/sha256"
	"encoding/binary"
	"fmt"

	"golang.org/x/crypto/hkdf"
)

func clusterKeyMaterial(mainKey []byte, index uint32) ([]byte, headerKey, error) {
	key, err := deriveKey(mainKey, nil, binary.LittleEndian.AppendUint32([]byte(ClusterKeyInfo), index))
	if err != nil {
		return nil, headerKey{}, fmt.Errorf("failed to derive cluster key: %w", err)
	}
	var material headerKey
	if err := binary.Read(hkdf.New(sha256.New, key, nil, []byte(ClusterKeyMaterialInfo)), binary.LittleEndian, &material); err != nil {
		return nil, headerKey{}, fmt.Errorf("failed to derive cluster header key: %w", err)
	}
	return key, material, nil
}

