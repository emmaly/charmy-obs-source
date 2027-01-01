// SPDX-License-Identifier: GPL-2.0-or-later

// Command winsdk makes the folder a Windows build of the plugin is configured
// against: the headers of one OBS release, import libraries made from its own
// DLLs, and the libcurl and Qt that OBS was built with. Everything it fetches
// comes from the OBS project and is held to a SHA-256 below. Run it in a Visual
// Studio x64 prompt, since it calls lib.exe.
//
//	winsdk <folder>
package main

import (
	"archive/tar"
	"archive/zip"
	"compress/gzip"
	"crypto/sha256"
	"debug/pe"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"
)

// version is the oldest OBS the plugin supports. A plugin made with its Qt runs
// in every later OBS with Qt 6, and one made with a newer Qt may not run in it.
const version = "31.1.0"

type file struct{ url, sha256 string }

const (
	releases = "https://github.com/obsproject/obs-studio/releases/download/" + version + "/OBS-Studio-" + version
	deps     = "https://github.com/obsproject/obs-deps/releases/download/2025-05-23/windows-deps-"
)

// The first two hashes are in the release's notes, and the others in that
// release's buildspec.json.
var (
	sources = file{releases + "-Sources.tar.gz", "b0161b0071667b1d37f045e215be853a87dd631ad490875af090de893dcf73a8"}
	program = file{releases + "-Windows-x64.zip", "551cb5c48b3103a4fc5a691eaa1e315e4fb40ffa1bc4e06b8eb4a01850af7f65"}
	curl    = file{deps + "2025-05-23-x64.zip", "88dc7bab50542b4b58194cdd5d7e6f4b73cde7c0d1ee7a040a6d9c9df05187b1"}
	qt      = file{deps + "qt6-2025-05-23-x64.zip", "bd80383dc799c0bba2f7fae793613b3fbd2cc3a3712b3d3b63b490721d187d9e"}
)

func main() {
	if len(os.Args) != 2 {
		fmt.Fprintln(os.Stderr, "usage: winsdk <folder>")
		os.Exit(2)
	}
	if err := run(os.Args[1]); err != nil {
		fmt.Fprintln(os.Stderr, "winsdk:", err)
		os.Exit(1)
	}
}

func run(out string) error {
	out, err := filepath.Abs(out)
	if err != nil {
		return err
	}
	cache := filepath.Join(out, "cache")
	if err := os.MkdirAll(cache, 0o755); err != nil {
		return err
	}
	paths := map[file]string{}
	for _, f := range []file{sources, program, curl, qt} {
		if paths[f], err = fetch(cache, f); err != nil {
			return err
		}
	}
	// The headers, without the sources' top folder.
	headers := map[string]string{"libobs/": "include/", "frontend/api/": "include/", "deps/w32-pthreads/": "include/"}
	if err := untar(paths[sources], out, func(name string) string {
		_, name, _ = strings.Cut(name, "/")
		if !strings.HasSuffix(name, ".h") && !strings.HasSuffix(name, ".hpp") {
			return ""
		}
		for from, to := range headers {
			if rest, ok := strings.CutPrefix(name, from); ok {
				return to + rest
			}
		}
		return ""
	}); err != nil {
		return err
	}
	if err := write(out, "include/obsconfig.h", "#pragma once\n#define OBS_RELEASE_CANDIDATE 0\n#define OBS_BETA 0\n"); err != nil {
		return err
	}
	for archive, to := range map[file]string{program: "obs/", curl: "deps/", qt: "qt6/"} {
		if err := unzip(paths[archive], filepath.Join(out, to)); err != nil {
			return err
		}
	}
	for _, name := range []string{"obs", "obs-frontend-api", "w32-pthreads"} {
		if err := importLibrary(out, name); err != nil {
			return fmt.Errorf("%s: %w", name, err)
		}
	}
	return packages(out)
}

// fetch gives the file's path in the cache, and keeps nothing with another hash.
func fetch(cache string, f file) (string, error) {
	path := filepath.Join(cache, f.url[strings.LastIndexByte(f.url, '/')+1:])
	if have, err := os.Open(path); err == nil {
		sum, err := hash(have, io.Discard)
		have.Close()
		if err == nil && sum == f.sha256 {
			return path, nil
		}
	}
	fmt.Println("fetching", f.url)
	client := http.Client{Timeout: 20 * time.Minute}
	res, err := client.Get(f.url)
	if err != nil {
		return "", err
	}
	defer res.Body.Close()
	if res.StatusCode != http.StatusOK {
		return "", fmt.Errorf("%s: %s", f.url, res.Status)
	}
	part, err := os.CreateTemp(cache, "part-*")
	if err != nil {
		return "", err
	}
	defer os.Remove(part.Name())
	sum, err := hash(res.Body, part)
	if err = errors.Join(err, part.Close()); err != nil {
		return "", err
	}
	if sum != f.sha256 {
		return "", fmt.Errorf("%s: its SHA-256 is %s, not %s", f.url, sum, f.sha256)
	}
	return path, os.Rename(part.Name(), path)
}

func hash(from io.Reader, to io.Writer) (string, error) {
	h := sha256.New()
	_, err := io.Copy(io.MultiWriter(h, to), from)
	return hex.EncodeToString(h.Sum(nil)), err
}

func untar(path, out string, where func(string) string) error {
	f, err := os.Open(path)
	if err != nil {
		return err
	}
	defer f.Close()
	z, err := gzip.NewReader(f)
	if err != nil {
		return err
	}
	for r := tar.NewReader(z); ; {
		h, err := r.Next()
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
		if to := where(h.Name); h.Typeflag == tar.TypeReg && to != "" {
			if err := save(out, to, r); err != nil {
				return err
			}
		}
	}
}

func unzip(path, out string) error {
	z, err := zip.OpenReader(path)
	if err != nil {
		return err
	}
	defer z.Close()
	for _, f := range z.File {
		if f.FileInfo().IsDir() {
			continue
		}
		r, err := f.Open()
		if err != nil {
			return err
		}
		err = save(out, strings.ReplaceAll(f.Name, `\`, "/"), r)
		if err = errors.Join(err, r.Close()); err != nil {
			return err
		}
	}
	return nil
}

// save writes one file under out, and no other place.
func save(out, name string, from io.Reader) error {
	name = filepath.FromSlash(name)
	if !filepath.IsLocal(name) {
		return fmt.Errorf("%q leaves the folder", name)
	}
	path := filepath.Join(out, name)
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	f, err := os.Create(path)
	if err != nil {
		return err
	}
	_, err = io.Copy(f, from)
	return errors.Join(err, f.Close())
}

func write(out, name, text string) error { return save(out, name, strings.NewReader(text)) }

// importLibrary makes lib/<name>.lib from the names <name>.dll exports.
func importLibrary(out, name string) error {
	names, err := exports(filepath.Join(out, "obs", "bin", "64bit", name+".dll"))
	if err != nil {
		return err
	}
	if err := write(out, "lib/"+name+".def", "LIBRARY "+name+".dll\nEXPORTS\n"+strings.Join(names, "\n")+"\n"); err != nil {
		return err
	}
	lib := filepath.Join(out, "lib", name)
	cmd := exec.Command("lib.exe", "/nologo", "/machine:x64", "/def:"+lib+".def", "/out:"+lib+".lib")
	cmd.Stdout, cmd.Stderr = os.Stdout, os.Stderr
	return cmd.Run()
}

// exports reads the names in a 64-bit DLL's export table.
func exports(path string) ([]string, error) {
	f, err := pe.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	h, ok := f.OptionalHeader.(*pe.OptionalHeader64)
	if !ok {
		return nil, errors.New("not a 64-bit DLL")
	}
	// at gives the bytes from an address to the end of its section.
	at := func(address uint32) ([]byte, error) {
		for _, s := range f.Sections {
			if address >= s.VirtualAddress && address-s.VirtualAddress < s.Size {
				data, err := s.Data()
				if err != nil {
					return nil, err
				}
				if from := int(address - s.VirtualAddress); from < len(data) {
					return data[from:], nil
				}
			}
		}
		return nil, fmt.Errorf("no section holds %#x", address)
	}
	table, err := at(h.DataDirectory[pe.IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress)
	if err != nil {
		return nil, err
	}
	if len(table) < 40 {
		return nil, errors.New("the export table is cut short")
	}
	count := int(binary.LittleEndian.Uint32(table[24:]))
	pointers, err := at(binary.LittleEndian.Uint32(table[32:]))
	if err != nil {
		return nil, err
	}
	if count == 0 || len(pointers) < 4*count {
		return nil, errors.New("no names are exported")
	}
	names := make([]string, count)
	for i := range names {
		text, err := at(binary.LittleEndian.Uint32(pointers[4*i:]))
		if err != nil {
			return nil, err
		}
		name, _, ok := strings.Cut(string(text[:min(len(text), 512)]), "\x00")
		if !ok || name == "" {
			return nil, errors.New("an exported name has no end")
		}
		names[i] = name
	}
	return names, nil
}

// packages writes what CMake's find_package reads.
func packages(out string) error {
	const config = `get_filename_component(_sdk "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT TARGET OBS::%[1]s)
  add_library(OBS::%[1]s SHARED IMPORTED)
  set_target_properties(OBS::%[1]s PROPERTIES
    IMPORTED_IMPLIB "${_sdk}/lib/%[2]s.lib"
    IMPORTED_LOCATION "${_sdk}/obs/bin/64bit/%[2]s.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${_sdk}/include"
    INTERFACE_COMPILE_DEFINITIONS HAVE_OBSCONFIG_H)
endif()
`
	const versions = `set(PACKAGE_VERSION "` + version + `")
if(NOT PACKAGE_FIND_VERSION VERSION_GREATER PACKAGE_VERSION)
  set(PACKAGE_VERSION_COMPATIBLE TRUE)
endif()
`
	for name, dll := range map[string]string{"libobs": "obs", "obs-frontend-api": "obs-frontend-api"} {
		if err := write(out, "cmake/"+name+"Config.cmake", fmt.Sprintf(config, name, dll)); err != nil {
			return err
		}
		if err := write(out, "cmake/"+name+"ConfigVersion.cmake", versions); err != nil {
			return err
		}
	}
	return nil
}
