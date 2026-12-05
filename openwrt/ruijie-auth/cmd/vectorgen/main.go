// Command vectorgen emits a machine-readable corpus of protocol outputs
// produced by the frozen Go reference implementation.
//
// The C port reads the same file with src/vectorcheck.c and must reproduce
// every byte. Format is one record per line, fields separated by spaces, all
// binary payloads hex encoded:
//
//	CRC16 <in> <out>
//	OBF   <in> <out>
//	PAD16 <len> <padded>
//	MD4   <in> <out16>
//	MD5   <in> <out16>
//	RC4   <data> <key> <out>
//	ENC   <user> <pass> <iv16> <out>
//	MAC   <input> <1|0> <normalized>
//	CHASH <peer16> <auth16> <user> <out8>
//	NTRESP <auth16> <peer16> <user> <pass> <out24>
//	MSRESP <request> <user> <pass> <peer16> <out>
//	TAIL  <user> <pass> <mac> <ip> <mask> <gw> <dhcp> <ipstr> <ipv6> <sid>
//	      <iv16> <nonce> <fp> <svc> <ver> <flag> <hdrflag> <out|ERR>
package main

import (
	"bufio"
	"crypto/md5"
	"encoding/hex"
	"fmt"
	"math/rand"
	"os"
	"strings"

	"ruijie-auth/internal/protocol"
)

func mustHex(s string) []byte {
	b, err := hex.DecodeString(s)
	if err != nil {
		panic(err)
	}
	return b
}

func upperHex(b []byte) []byte {
	return []byte(strings.ToUpper(hex.EncodeToString(b)))
}

var out = bufio.NewWriter(os.Stdout)

// h/hs encode a payload; an empty payload becomes "-" so the space-separated
// record keeps a fixed field count (the C reader treats "-" as empty).
func h(b []byte) string {
	if len(b) == 0 {
		return "-"
	}
	return hex.EncodeToString(b)
}

func hs(s string) string {
	if s == "" {
		return "-"
	}
	return hex.EncodeToString([]byte(s))
}

func line(format string, args ...interface{}) {
	fmt.Fprintf(out, format+"\n", args...)
}

func raw(data []byte) []byte {
	b := make([]byte, len(data))
	copy(b, data)
	return b
}

func main() {
	defer out.Flush()

	// --- CRC16 ---
	crcInputs := [][]byte{
		{},
		{0x00},
		{0x00, 0x00, 0x13, 0x11, 0x01, 192, 168, 1, 100, 255, 255, 255, 0, 192, 168, 1, 1, 192, 168, 1, 1},
		raw(make([]byte, 100)),
		[]byte("ruijie-campus-auth"),
	}
	for i, in := range crcInputs {
		if i == 3 {
			for j := range in {
				in[j] = byte(j * 7)
			}
		}
		c := protocol.CRC16XMODEM(in)
		line("CRC16 %s %02x%02x", h(in), byte(c>>8), byte(c))
	}

	// --- Obfuscate ---
	for _, n := range []int{0, 1, 2, 7, 23, 64, 255} {
		in := make([]byte, n)
		for i := range in {
			in[i] = byte((i*37 + n) & 0xFF)
		}
		line("OBF %s %s", h(in), h(protocol.Obfuscate(in)))
	}

	// --- Pad16 ---
	for n := 0; n <= 80; n++ {
		line("PAD16 %d %d", n, len(protocol.Pad16(make([]byte, n))))
	}

	// --- MD4 / MD5 ---
	mdInputs := [][]byte{
		{},
		[]byte("abc"),
		[]byte("hello"),
		raw(make([]byte, 55)),
		raw(make([]byte, 56)),
		raw(make([]byte, 63)),
		raw(make([]byte, 64)),
		raw(make([]byte, 119)),
		raw(make([]byte, 120)),
		[]byte("Zxh20051019@"),
	}
	for i, in := range mdInputs {
		if i >= 3 && i <= 8 {
			for j := range in {
				in[j] = byte(j & 0xFF)
			}
		}
		line("MD4 %s %s", h(in), h(protocol.MD4Hash(in)))
		sum := md5.Sum(in)
		line("MD5 %s %s", h(in), h(sum[:]))
	}

	// --- RC4 ---
	key := []byte("com.ruijie.www")
	for _, n := range []int{0, 1, 16, 100} {
		data := make([]byte, n)
		for i := range data {
			data[i] = byte(i*11 + n)
		}
		line("RC4 %s %s %s", h(data), h(key), h(protocol.RC4Transform(data, key)))
	}
	line("RC4 %s %s %s", h([]byte("abc")), "", h(protocol.RC4Transform([]byte("abc"), nil)))

	// --- EncryptCredentials ---
	iv := []byte{0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
		0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10}
	credCases := []struct{ user, pass string }{
		{"", ""},
		{"student", ""},
		{"student", "Zxh20051019@"},
		{"a-much-longer-account-name", "0123456789abcdef0123456789abcdef"},
		{"中文账号", "密码pass"},
	}
	for _, c := range credCases {
		enc, err := protocol.EncryptCredentials([]byte(c.user), []byte(c.pass), iv)
		if err != nil {
			line("ENC %s %s %s ERR", hs(c.user), hs(c.pass), h(iv))
			continue
		}
		line("ENC %s %s %s %s", hs(c.user), hs(c.pass), h(iv), h(enc))
	}

	// --- NormalizeMAC ---
	macs := []string{
		"aa:bb:cc:dd:ee:ff",
		"AA-BB-CC-DD-EE-FF",
		"AABBCCDDEEFF",
		"  a1:b2:c3:d4:e5:f6  ",
		"aa:bb:cc:dd:ee",
		"gg:bb:cc:dd:ee:ff",
		"",
		"aa:bb:cc:dd:ee:ff:00",
	}
	for _, m := range macs {
		n := protocol.NormalizeMAC(m)
		status := "0"
		if n != "" {
			status = "1"
		}
		line("MAC %s %s %s", hs(m), status, hs(n))
	}

	// --- MSCHAPv2 ---
	auth := []byte{0x5b, 0x5e, 0x09, 0x51, 0x0b, 0x43, 0x5b, 0x3f,
		0x6b, 0x63, 0x7b, 0x9f, 0x10, 0x30, 0x25, 0x1d}
	peer := []byte{0x21, 0x4a, 0x1f, 0x2b, 0x33, 0x4c, 0x5d, 0x6e,
		0x7f, 0x80, 0x91, 0xa2, 0xb3, 0xc4, 0xd5, 0xe6}
	users := []string{"User", `DOMAIN\User`, `域\学生`, "plain"}
	for _, u := range users {
		line("CHASH %s %s %s %s", h(peer), h(auth), hs(u),
			h(protocol.ChallengeHash(peer, auth, u)))
		line("NTRESP %s %s %s %s %s", h(auth), h(peer), hs(u), hs("clientPass"),
			h(protocol.GenerateNTResponse(auth, peer, u, "clientPass")))
	}

	// Synthetic EAP-Request/MSCHAPv2 challenge packet.
	req := make([]byte, 5+5+16+len("Server"))
	req[0] = 1
	req[1] = 0x12
	req[2] = byte(len(req) >> 8)
	req[3] = byte(len(req))
	req[4] = 26
	req[5] = 1
	req[6] = 0x34
	req[7] = byte((5 + 16 + len("Server")) >> 8)
	req[8] = byte(5 + 16 + len("Server"))
	req[9] = 16
	copy(req[10:26], auth)
	copy(req[26:], "Server")

	ch, err := protocol.TryParseChallenge(req)
	if err != nil {
		line("MSRESP ERR")
	} else {
		resp, err := protocol.BuildResponse(ch, "student", "Zxh20051019@", peer)
		if err != nil {
			line("MSRESP ERR")
		} else {
			line("MSRESP %s %s %s %s %s", h(req), hs("student"),
				hs("Zxh20051019@"), h(peer), h(resp))
		}
	}

	// --- BuildTail ---
	tailCases := []struct {
		user, pass, mac string
		net             protocol.NetworkInfo
		nonce           string
		fp              string
		svc             string
		ver             []byte
		flag            []byte
		headerFlag      int
	}{
		{"student", "Zxh20051019@", "aa:bb:cc:dd:ee:ff",
			protocol.NetworkInfo{IP: "10.11.12.13", Netmask: "255.255.255.0",
				Gateway: "10.11.12.1", DHCP: "10.11.12.1"},
			"0123456789ABCDEF0123456789ABCDEF",
			"00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDDEEFF0011",
			"", nil, nil, 1},
		{"", "", "AABBCCDDEEFF",
			protocol.NetworkInfo{},
			"00001111222233334444555566667777",
			"FFFF0000FFFF0000FFFF0000FFFF0000FFFF0000FFFF0000FFFF0000FFFF0000FFFF0000FFFF0000FFFF0000FFFF0000",
			"", nil, nil, 0},
		{"user", "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
			"11-22-33-44-55-66",
			protocol.NetworkInfo{IP: "192.168.1.100", Netmask: "255.255.255.0",
				Gateway: "192.168.1.1", DHCP: "192.168.1.1",
				IPString: "192.168.1.100", IPv6: []byte{0xfe, 0x80, 1, 2},
				StaticID: []byte("STATIC-ID-0123456789")},
			"AAAABBBBCCCCDDDDEEEEFFFF00001111",
			"0102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A3B3C3D3E3F40",
			"Ruijie-School", []byte{0x06, 0x56, 0x00, 0x00}, []byte{0x01}, 1},
		{"unicode", "密码pass", "aa:bb:cc:dd:ee:ff",
			protocol.NetworkInfo{IP: "0.0.0.0", IPv6: make([]byte, 16)},
			"1234567890ABCDEF1234567890ABCDEF",
			"ABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABAB",
			"", []byte{0x06, 0x56, 0x00, 0x00}, []byte{0x01}, 2},
	}
	for _, c := range tailCases {
		opts := &protocol.TailOptions{
			Nonce:       []byte(c.nonce),
			Fingerprint: []byte(c.fp),
		}
		if c.svc != "" {
			opts.ServiceName = []byte(c.svc)
		}
		if c.ver != nil {
			opts.ClientVersion = c.ver
		}
		if c.flag != nil {
			opts.ClientFlag = c.flag
		}
		opts.HeaderFlag = c.headerFlag
		tail, err := protocol.BuildTail([]byte(c.user), []byte(c.pass),
			c.mac, c.net, iv, opts)
		if err != nil {
			line("TAIL %s %s %s %s %s %s %s %s %s %s %s %s %s %s %s %s %d ERR",
				hs(c.user), hs(c.pass), hs(c.mac), hs(c.net.IP), hs(c.net.Netmask),
				hs(c.net.Gateway), hs(c.net.DHCP), hs(c.net.IPString), h(c.net.IPv6),
				h(c.net.StaticID), h(iv), hs(c.nonce), hs(c.fp), hs(c.svc),
				h(c.ver), h(c.flag), c.headerFlag)
			continue
		}
		line("TAIL %s %s %s %s %s %s %s %s %s %s %s %s %s %s %s %s %d %s",
			hs(c.user), hs(c.pass), hs(c.mac), hs(c.net.IP), hs(c.net.Netmask),
			hs(c.net.Gateway), hs(c.net.DHCP), hs(c.net.IPString), h(c.net.IPv6),
			h(c.net.StaticID), h(iv), hs(c.nonce), hs(c.fp), hs(c.svc),
			h(c.ver), h(c.flag), c.headerFlag, h(tail))
	}

	// --- RFC 2759 canonical MSCHAPv2 vector ---
	// The repository's own selftest asserts this exact NT-Response, and it is
	// the published RFC value, so it anchors the C port to something external
	// to the Go implementation.
	{
		rfcAuth := mustHex("5B5D7C7D7B3F2F3E3C2C602132262628")
		rfcPeer := mustHex("21402324255E262A28295F2B3A337C7E")
		line("CHASH %s %s %s %s", h(rfcPeer), h(rfcAuth), hs("User"),
			h(protocol.ChallengeHash(rfcPeer, rfcAuth, "User")))
		line("NTRESP %s %s %s %s %s", h(rfcAuth), h(rfcPeer), hs("User"),
			hs("clientPass"), h(protocol.GenerateNTResponse(rfcAuth, rfcPeer, "User", "clientPass")))
	}

	// --- randomized tails ---
	// A fixed seed keeps the corpus reproducible while covering multi-block
	// passwords, empty fields, odd header flags and maximal fingerprints.
	rng := rand.New(rand.NewSource(20261205))
	ip := func() string {
		switch rng.Intn(4) {
		case 0:
			return ""
		case 1:
			return "0.0.0.0"
		}
		return fmt.Sprintf("%d.%d.%d.%d", 10+rng.Intn(200), rng.Intn(256),
			rng.Intn(256), 1+rng.Intn(254))
	}
	ascii := func(max int) string {
		n := rng.Intn(max + 1)
		var b strings.Builder
		for i := 0; i < n; i++ {
			b.WriteByte(byte(0x21 + rng.Intn(0x5E)))
		}
		return b.String()
	}
	for i := 0; i < 300; i++ {
		user := ascii(24)
		pass := ascii(40)
		macAddr := fmt.Sprintf("%02x:%02x:%02x:%02x:%02x:%02x",
			rng.Intn(256), rng.Intn(256), rng.Intn(256), rng.Intn(256),
			rng.Intn(256), rng.Intn(256))
		ipv6 := make([]byte, rng.Intn(17))
		rng.Read(ipv6)
		sid := make([]byte, rng.Intn(65))
		rng.Read(sid)
		nonce := make([]byte, 16)
		rng.Read(nonce)
		fp := make([]byte, 64)
		rng.Read(fp)
		svc := make([]byte, rng.Intn(33))
		rng.Read(svc)
		var ver, flag []byte
		if i%3 == 0 {
			ver = []byte{0x06, 0x56, 0x00, 0x00}
			flag = []byte{0x01}
		}
		net := protocol.NetworkInfo{
			IP: ip(), Netmask: ip(), Gateway: ip(), DHCP: ip(),
			IPString: ip(), IPv6: ipv6, StaticID: sid,
		}
		opts := &protocol.TailOptions{
			Nonce:       upperHex(nonce),
			Fingerprint: upperHex(fp),
			ServiceName: svc,
			HeaderFlag:  1 + rng.Intn(3),
		}
		if ver != nil {
			opts.ClientVersion = ver
			opts.ClientFlag = flag
		}
		tail, err := protocol.BuildTail([]byte(user), []byte(pass), macAddr, net, iv, opts)
		if err != nil {
			line("TAIL %s %s %s %s %s %s %s %s %s %s %s %s %s %s %s %s %d ERR",
				hs(user), hs(pass), hs(macAddr), hs(net.IP), hs(net.Netmask),
				hs(net.Gateway), hs(net.DHCP), hs(net.IPString), h(net.IPv6),
				h(net.StaticID), h(iv), hs(string(opts.Nonce)), hs(string(opts.Fingerprint)),
				hs(string(svc)), h(ver), h(flag), opts.HeaderFlag)
			continue
		}
		line("TAIL %s %s %s %s %s %s %s %s %s %s %s %s %s %s %s %s %d %s",
			hs(user), hs(pass), hs(macAddr), hs(net.IP), hs(net.Netmask),
			hs(net.Gateway), hs(net.DHCP), hs(net.IPString), h(net.IPv6),
			h(net.StaticID), h(iv), hs(string(opts.Nonce)), hs(string(opts.Fingerprint)),
			hs(string(svc)), h(ver), h(flag), opts.HeaderFlag, h(tail))
	}

	fmt.Fprintln(out, "END")
}
