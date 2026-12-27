// rpcs3/Crypto's AES on libretro-common's (crypto/crypto.h), through the
// core's own helpers and the shapes its callers use, against the published
// vectors:
//
// - aescbc128_decrypt/encrypt (EDAT, SDAT, cellSysmodule) on SP 800-38A
//   F.2.1/F.2.2, the IV given back zeroed, and a length that is not whole
//   blocks leaving the output as it was, as PolarSSL's did;
// - AES-256-CBC (the SELF metadata) on F.2.5/F.2.6;
// - aesecb128_encrypt on FIPS-197 C.1;
// - cmac_hash_compare/forge (EDAT, NPD) on RFC 4493's four lengths;
// - hmac_hash_compare/forge (EDAT) with the 16-byte keys they are given,
//   whose 20-byte MAC was written into a buffer of the key's length;
// - the PKG stream cipher: a big-endian be_t<u128> position as the counter
//   of aes_ctr128_crypt, against the block-by-block ECB it replaced, across
//   a carry out of the low 64 bits;
// - EDATADecrypter (EDAT, SDAT): files made here in every form there is -
//   encrypted or not, each kind of hash, hashes apart or in front of their
//   blocks, compressed or not - read whole, in small pieces, from anywhere,
//   by several threads at a time, and damaged.
//
// Built by `make check` from the core's own objects and archives, the same
// link as the core's with this main. C++: the helpers and be_t are.

#include "stdafx.h"
#include "Crypto/utils.h"
#include "Crypto/key_vault.h"
#include "Crypto/unedat.h"

#include "edat_lz_encode.h"

#include <crypto/crypto.h>

#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

static int failures = 0;

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static std::vector<u8> unhex(const char* s)
{
	std::vector<u8> out;
	for (; s[0] && s[1]; s += 2)
	{
		auto v = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
		out.push_back(static_cast<u8>(v(s[0]) << 4 | v(s[1])));
	}
	return out;
}

static const char* const F2_PT =
	"6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
	"30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710";

static void cbc()
{
	const auto key = unhex("2b7e151628aed2a6abf7158809cf4f3c");
	const auto pt  = unhex(F2_PT);
	const auto ct  = unhex(
		"7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"
		"73bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7");
	const auto iv0 = unhex("000102030405060708090a0b0c0d0e0f");
	std::vector<u8> out(64);
	u8 iv[16];

	std::memcpy(iv, iv0.data(), 16);
	aescbc128_encrypt(key.data(), iv, pt.data(), out.data(), 64);
	CHECK(out == ct);
	CHECK(std::memcmp(iv, std::vector<u8>(16).data(), 16) == 0);

	std::memcpy(iv, iv0.data(), 16);
	aescbc128_decrypt(key.data(), iv, ct.data(), out.data(), 64);
	CHECK(out == pt);

	// In place, as the EDAT blocks are
	std::memcpy(iv, iv0.data(), 16);
	out = ct;
	aescbc128_decrypt(key.data(), iv, out.data(), out.data(), 64);
	CHECK(out == pt);

	// Not whole blocks: nothing done
	std::memcpy(iv, iv0.data(), 16);
	std::vector<u8> untouched(64, 0x5a);
	out = untouched;
	aescbc128_decrypt(key.data(), iv, ct.data(), out.data(), 40);
	CHECK(out == untouched);
}

static void cbc256()
{
	const auto key = unhex("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4");
	const auto pt  = unhex(F2_PT);
	const auto ct  = unhex(
		"f58c4c04d6e5f1ba779eabfb5f7bfbd69cfc4e967edb808d679f777bc6702c7d"
		"39f23369a9d9bacfa530e26304231461b2eb05e2c39be9fcda6c19078c6a9d1b");
	auto iv = unhex("000102030405060708090a0b0c0d0e0f");
	std::vector<u8> out = ct;
	aes_ctx aes;

	CHECK(aes_init(&aes, key.data(), 32) == 0);
	aes_cbc_decrypt(&aes, iv.data(), out.data(), out.data(), out.size());
	CHECK(out == pt);
}

static void ecb()
{
	const auto key = unhex("000102030405060708090a0b0c0d0e0f");
	const auto pt  = unhex("00112233445566778899aabbccddeeff");
	const auto ct  = unhex("69c4e0d86a7b0430d8cdb78070b4c55a");
	std::vector<u8> out(16);
	aes_ctx aes;

	aesecb128_encrypt(key.data(), pt.data(), out.data());
	CHECK(out == ct);

	CHECK(aes_init(&aes, key.data(), 16) == 0);
	aes_decrypt_block(&aes, ct.data(), out.data());
	CHECK(out == pt);
}

static void cmac()
{
	const auto key = unhex("2b7e151628aed2a6abf7158809cf4f3c");
	const auto msg = unhex(F2_PT);
	static const struct { usz len; const char* mac; } v[] =
	{
		{ 0,  "bb1d6929e95937287fa37d129b756746" },
		{ 16, "070a16b46b4d4144f79bdd9dd04a287c" },
		{ 40, "dfa66747de9ae63030ca32611497c827" },
		{ 64, "51f0bebf7e3b9d92fc49741779363cfe" },
	};

	for (const auto& t : v)
	{
		const auto mac = unhex(t.mac);
		u8 forged[16];
		cmac_hash_forge(key.data(), 0x10, msg.data(), t.len, forged);
		CHECK(std::memcmp(forged, mac.data(), 16) == 0);
		CHECK(cmac_hash_compare(key.data(), 0x10, msg.data(), t.len, mac.data(), 0x10));

		auto wrong = mac;
		wrong[15] ^= 1;
		CHECK(!cmac_hash_compare(key.data(), 0x10, msg.data(), t.len, wrong.data(), 0x10));
	}
}

static void hmac()
{
	// A 16-byte key, as the EDAT hash keys are
	const auto key = unhex("000102030405060708090a0b0c0d0e0f");
	static const char msg[] = "what do ya want for nothing?";
	const auto mac = unhex("6a05036057f3095eca5df5fe3307949bf9d7c278");
	const u8* m = reinterpret_cast<const u8*>(msg);
	u8 forged[20];

	hmac_hash_forge(key.data(), 0x10, m, sizeof(msg) - 1, forged);
	CHECK(std::memcmp(forged, mac.data(), 20) == 0);

	// The first 16 bytes of the MAC under a 16-byte key, and all 20
	CHECK(hmac_hash_compare(key.data(), 0x10, m, sizeof(msg) - 1, mac.data(), 0x10));
	CHECK(hmac_hash_compare(key.data(), 0x10, m, sizeof(msg) - 1, mac.data(), 0x14));

	auto wrong = mac;
	wrong[3] ^= 1;
	CHECK(!hmac_hash_compare(key.data(), 0x10, m, sizeof(msg) - 1, wrong.data(), 0x10));
}

static void pkg_stream()
{
	const auto key = unhex("2b7e151628aed2a6abf7158809cf4f3c");
	aes_ctx aes;
	CHECK(aes_init(&aes, key.data(), 16) == 0);

	// Starts a few blocks before the low 64 bits wrap, so the carry runs into the high half
	const u128 start = (u128{0x0123456789abcdefull} << 64) | 0xfffffffffffffffcull;
	const usz blocks = 37;

	std::vector<u8> data(blocks * 16);
	for (usz i = 0; i < data.size(); i++)
		data[i] = static_cast<u8>(i * 7 + 3);

	// What unpkg did: the big-endian position through ECB a block at a time
	std::vector<u8> ref = data;
	be_t<u128> input = start;
	for (usz i = 0; i < blocks; i++, input++)
	{
		u8 ks[16];
		aes_encrypt_block(&aes, reinterpret_cast<const u8*>(&input), ks);
		for (usz j = 0; j < 16; j++)
			ref[i * 16 + j] ^= ks[j];
	}

	// What it does
	be_t<u128> ctr = start;
	aes_ctr128_crypt(&aes, reinterpret_cast<u8*>(&ctr), data.data(), data.data(), data.size());

	CHECK(data == ref);
	CHECK(ctr.value() == start + blocks);
}

// An SDAT of @plain: as a game's is made, for the reader above to take apart
static std::vector<u8> make_edat(const std::vector<u8>& plain, u32 flags, s32 version, u32 block_size)
{
	const bool compressed = (flags & EDAT_COMPRESSED_FLAG) != 0;
	const bool in_front = !compressed && (flags & EDAT_FLAG_0x20) != 0;
	const bool wrapped = (flags & EDAT_ENCRYPTED_KEY_FLAG) != 0;
	const u32 blocks = static_cast<u32>((plain.size() + block_size - 1) / block_size);
	const u32 meta_size = compressed || in_front ? 0x20 : 0x10;

	std::vector<u8> file(0x100 + (in_front ? 0 : blocks * meta_size));

	const auto put32 = [](u8* p, u32 v) { const be_t<u32> b = v; std::memcpy(p, &b, 4); };

	std::memcpy(file.data(), "NPD", 4);
	put32(&file[4], version);
	put32(&file[8], 3);
	for (u32 i = 0; i < 0x40; i++)
		file[0x40 + i] = static_cast<u8>(i * 11 + 5);
	put32(&file[0x80], flags | SDAT_FLAG);
	put32(&file[0x84], block_size);
	put32(&file[0x8c], static_cast<u32>(plain.size()));

	u8 digest[16], dev_hash[16], dec_key[16];
	std::memcpy(digest, &file[0x40], 16);
	std::memcpy(dev_hash, &file[0x60], 16);
	for (u32 i = 0; i < 16; i++)
		dec_key[i] = dev_hash[i] ^ SDAT_KEY[i];

	const auto unwrap = [&](const u8* key, u8* out)
	{
		u8 iv[16];
		std::memcpy(iv, EDAT_IV, 16);
		if (wrapped)
			aescbc128_decrypt(version == 4 ? EDAT_KEY_1 : EDAT_KEY_0, iv, key, out, 16);
		else
			std::memcpy(out, key, 16);
	};

	auto packer = std::make_unique<lzenc>();

	for (u32 n = 0; n < blocks; n++)
	{
		const usz at = usz{n} * block_size;
		std::vector<u8> data(plain.begin() + at, plain.begin() + std::min<usz>(plain.size(), at + block_size));

		// Two of three are packed, one of those as it is
		const bool packed = compressed && n % 3 != 1;
		if (packed && n % 3 == 2)
		{
			std::vector<u8> raw(5);
			raw[0] = 0xFF;
			put32(&raw[1], static_cast<u32>(data.size()));
			raw.insert(raw.end(), data.begin(), data.end());
			data = raw;
		}
		else if (packed)
		{
			lzenc_encode(packer.get(), data.data(), data.size(), n % 9, data.size() != block_size);
			data.assign(packer->out, packer->out + packer->size);
		}

		const usz length = data.size();
		data.resize((length + 15) & ~usz{15});

		u8 block_key[16]{}, key[16], hash[16], key_final[16], hash_final[20]{}, mac[20]{};
		if (version > 1)
			std::memcpy(block_key, dev_hash, 12);
		put32(block_key + 12, n);
		aesecb128_encrypt(dec_key, block_key, key);
		if (flags & EDAT_FLAG_0x10)
			aesecb128_encrypt(dec_key, key, hash);
		else
			std::memcpy(hash, key, 16);
		unwrap(key, key_final);
		unwrap(hash, hash_final);

		if (!(flags & (EDAT_FLAG_0x02 | EDAT_DEBUG_DATA_FLAG)))
		{
			u8 iv[16]{};
			if (version > 1)
				std::memcpy(iv, digest, 16);
			aescbc128_encrypt(key_final, iv, data.data(), data.data(), data.size());
		}

		if (!(flags & EDAT_FLAG_0x10))
			cmac_hash_forge(hash_final, 16, data.data(), data.size(), mac);
		else
			hmac_hash_forge(hash_final, (flags & EDAT_FLAG_0x20) ? 20 : 16, data.data(), data.size(), mac);

		u8 meta[0x20]{};
		std::memcpy(meta, mac, 16);

		if (compressed)
		{
			u8 dec[16]{};
			put32(dec + 4, static_cast<u32>(file.size()));
			put32(dec + 8, static_cast<u32>(length));
			put32(dec + 12, packed);
			static constexpr u8 a[4] = {0xC, 0x4, 0xC, 0x4}, b[4] = {0x8, 0x8, 0x0, 0x0};
			for (u32 i = 0; i < 16; i++)
				meta[16 + i] = dec[i] ^ (version > 1 ? meta[a[i / 4] + i % 4] ^ meta[b[i / 4] + i % 4] : 0);
			std::memcpy(&file[0x100 + n * 0x20], meta, 0x20);
		}
		else if (in_front)
		{
			// Two halves, and the last of a long hash where the second begins
			std::memcpy(meta + 16, mac + 16, 4);
			for (u32 i = 4; i < 16; i++)
				meta[16 + i] = static_cast<u8>(n + i);
			for (u32 i = 0; i < 16; i++)
				meta[i] = mac[i] ^ meta[16 + i];
			file.insert(file.end(), meta, meta + 0x20);
		}
		else
		{
			std::memcpy(&file[0x100 + n * 0x10], meta, 0x10);
		}

		file.insert(file.end(), data.begin(), data.end());
	}

	return file;
}

static void edat()
{
	static constexpr u32 forms[] =
	{
		0, EDAT_FLAG_0x02, EDAT_FLAG_0x10, EDAT_FLAG_0x20, EDAT_FLAG_0x10 | EDAT_FLAG_0x20,
		EDAT_FLAG_0x02 | EDAT_FLAG_0x10 | EDAT_FLAG_0x20 | EDAT_ENCRYPTED_KEY_FLAG,
		EDAT_ENCRYPTED_KEY_FLAG, EDAT_ENCRYPTED_KEY_FLAG | EDAT_FLAG_0x10,
		EDAT_ENCRYPTED_KEY_FLAG | EDAT_FLAG_0x10 | EDAT_FLAG_0x20, EDAT_DEBUG_DATA_FLAG,
		EDAT_COMPRESSED_FLAG, EDAT_COMPRESSED_FLAG | EDAT_FLAG_0x02, EDAT_COMPRESSED_FLAG | EDAT_FLAG_0x20,
		EDAT_COMPRESSED_FLAG | EDAT_FLAG_0x10 | EDAT_ENCRYPTED_KEY_FLAG, EDAT_COMPRESSED_FLAG | EDAT_DEBUG_DATA_FLAG,
	};

	constexpr u32 block = 0x1000;

	for (const u32 flags : forms)
	for (const s32 version : {1, 2, 4})
	for (const usz size : {usz{1}, usz{block}, usz{block * 9 + 0x640}, usz{block * 7 + 0x123}})
	{
		std::vector<u8> plain(size);
		for (usz i = 0; i < size; i++)
			plain[i] = static_cast<u8>(i % 1500 < 700 ? i / 40 : (i * 2654435761u) >> 23);

		const std::vector<u8> image = make_edat(plain, flags, version, block);
		const int before = failures;

		EDATADecrypter dec(fs::make_stream(std::vector<u8>(image)));
		CHECK(dec.ReadHeader());
		CHECK(dec.size() == size);

		// All of it, and past its end
		std::vector<u8> got(size + 64, 0xEE);
		CHECK(dec.read_at(0, got.data(), got.size()) == size);
		CHECK(!std::memcmp(got.data(), plain.data(), size) && got[size] == 0xEE);

		// In pieces, one after the other
		dec.seek(0, fs::seek_set);
		for (usz at = 0; at < size;)
		{
			const usz want = std::min<usz>(size - at, 1 + at % 777);
			u8 piece[800];
			CHECK(dec.read(piece, want) == want && !std::memcmp(piece, &plain[at], want));
			at += want;
		}

		// From anywhere, by three at a time
		std::thread readers[3];
		bool good[3]{};
		for (u32 t = 0; t < 3; t++)
			readers[t] = std::thread([&, t]()
			{
				std::vector<u8> mine(size + 2);
				u32 x = t * 77 + 5;
				bool ok = true;
				for (u32 i = 0; i < 150; i++)
				{
					x = x * 1664525u + 1013904223u;
					const usz at = (x >> 8) % size;
					const usz want = std::min<usz>(size - at, 1 + (x >> 4) % (i % 3 ? 900 : size));
					mine[want] = 0xEE;
					ok &= dec.read_at(at, mine.data(), want) == want && !std::memcmp(mine.data(), &plain[at], want) && mine[want] == 0xEE;
				}
				good[t] = ok;
			});
		for (std::thread& t : readers)
			t.join();
		CHECK(good[0] && good[1] && good[2]);

		if (failures != before)
			std::fprintf(stderr, "  flags 0x%x version %d size 0x%zx\n", flags, version, size);

		// Cut short or damaged: whatever comes of it, nothing is touched that is not the reader's
		for (u32 n = 0; n < 12; n++)
		{
			std::vector<u8> bad(image);
			if (n & 1)
				bad.resize(0x100 + (bad.size() - 0x100) * n / 12);
			else
				bad[0x100 + (bad.size() - 0x100) * n / 12] ^= 1 << (n / 2);
			EDATADecrypter hurt(fs::make_stream(std::move(bad)));
			if (hurt.ReadHeader(false))
			{
				got[size] = 0xEE;
				CHECK(hurt.ReadData(0, got.data(), size, false) <= size && got[size] == 0xEE);
			}
		}
	}
}

int main()
{
	cbc();
	cbc256();
	ecb();
	cmac();
	hmac();
	pkg_stream();
	edat();

	if (failures)
	{
		std::fprintf(stderr, "test_crypto_core: %d failed\n", failures);
		return 1;
	}

	std::printf("test_crypto_core: the core's AES-CBC, ECB, CMAC, HMAC and PKG stream match the published vectors, and EDATs read as they were made\n");
	return 0;
}
