#include "stdafx.h"
#include "key_vault.h"
#include "unedat.h"
#include <lrc_hash.h>
#include "edat_lz.h"
#include "utils.h"

#include "Emu/system_utils.hpp"

#include "util/asm.hpp"
#include "util/cctype.hpp"

#include <algorithm>
#include <span>

LOG_CHANNEL(edat_log, "EDAT");

void generate_key(int crypto_mode, int version, u8* key_final, u8* iv_final, const u8* key, const u8* iv)
{
	const int mode = crypto_mode & 0xF0000000;
	switch (mode)
	{
	case 0x10000000:
	{
		// Encrypted ERK.
		// Decrypt the key with EDAT_KEY + EDAT_IV and copy the original IV.
		u8 temp_iv[16]{};
		memcpy(temp_iv, EDAT_IV, 0x10);
		aescbc128_decrypt(const_cast<u8*>(version ? EDAT_KEY_1 : EDAT_KEY_0), temp_iv, key, key_final, 0x10);
		memcpy(iv_final, iv, 0x10);
		break;
	}
	case 0x20000000:
		// Default ERK.
		// Use EDAT_KEY and EDAT_IV.
		memcpy(key_final, version ? EDAT_KEY_1 : EDAT_KEY_0, 0x10);
		memcpy(iv_final, EDAT_IV, 0x10);
		break;
	case 0x00000000:
		// Unencrypted ERK.
		// Use the original key and iv.
		memcpy(key_final, key, 0x10);
		memcpy(iv_final, iv, 0x10);
		break;
	}
}

void generate_hash(int hash_mode, int version, u8* hash_final, const u8* hash)
{
	const int mode = hash_mode & 0xF0000000;
	switch (mode)
	{
	case 0x10000000:
	{
		// Encrypted HASH.
		// Decrypt the hash with EDAT_KEY + EDAT_IV.
		u8 temp_iv[16]{};
		memcpy(temp_iv, EDAT_IV, 0x10);
		aescbc128_decrypt(const_cast<u8*>(version ? EDAT_KEY_1 : EDAT_KEY_0), temp_iv, hash, hash_final, 0x10);
		break;
	}
	case 0x20000000:
		// Default HASH.
		// Use EDAT_HASH.
		memcpy(hash_final, version ? EDAT_HASH_1 : EDAT_HASH_0, 0x10);
		break;
	case 0x00000000:
		// Unencrypted ERK.
		// Use the original hash.
		memcpy(hash_final, hash, 0x10);
		break;
	};
}

// Decrypts data where it lies: the hash is taken of the encrypted data, so it is checked first and the data
// decrypted over itself after. Nothing is changed at @data unless the hash fits
static bool decrypt_in_place(int hash_mode, int crypto_mode, int version, u8* data, usz length, const u8* key, const u8* iv, const u8* hash, const u8* test_hash)
{
	u8 key_final[0x10] = {};
	u8 iv_final[0x10] = {};
	u8 hash_final_10[0x10] = {};
	u8 hash_final_14[0x14] = {};

	generate_key(crypto_mode, version, key_final, iv_final, key, iv);
	if ((hash_mode & 0xFF) == 0x01)
		generate_hash(hash_mode, version, hash_final_14, hash);
	else
		generate_hash(hash_mode, version, hash_final_10, hash);

	if ((crypto_mode & 0xFF) != 0x01 && (crypto_mode & 0xFF) != 0x02)
	{
		edat_log.error("Unknown crypto algorithm!");
		return false;
	}

	bool fits;

	if ((hash_mode & 0xFF) == 0x01) // 0x14 SHA1-HMAC
	{
		fits = hmac_hash_compare(hash_final_14, 0x14, data, length, test_hash, 0x14);
	}
	else if ((hash_mode & 0xFF) == 0x02) // 0x10 AES-CMAC
	{
		fits = cmac_hash_compare(hash_final_10, 0x10, data, length, test_hash, 0x10);
	}
	else if ((hash_mode & 0xFF) == 0x04) // 0x10 SHA1-HMAC
	{
		fits = hmac_hash_compare(hash_final_10, 0x10, data, length, test_hash, 0x10);
	}
	else
	{
		edat_log.error("Unknown hashing algorithm!");
		return false;
	}

	if (fits && (crypto_mode & 0xFF) == 0x02) // AES128-CBC
	{
		aescbc128_decrypt(key_final, iv_final, data, data, length);
	}

	return fits;
}

// EDAT/SDAT functions.
std::tuple<u64, s32, s32> dec_section(const u8* metadata)
{
	std::array<u8, 0x10> dec;
	dec[0x0] = (metadata[0xC] ^ metadata[0x8] ^ metadata[0x10]);
	dec[0x1] = (metadata[0xD] ^ metadata[0x9] ^ metadata[0x11]);
	dec[0x2] = (metadata[0xE] ^ metadata[0xA] ^ metadata[0x12]);
	dec[0x3] = (metadata[0xF] ^ metadata[0xB] ^ metadata[0x13]);
	dec[0x4] = (metadata[0x4] ^ metadata[0x8] ^ metadata[0x14]);
	dec[0x5] = (metadata[0x5] ^ metadata[0x9] ^ metadata[0x15]);
	dec[0x6] = (metadata[0x6] ^ metadata[0xA] ^ metadata[0x16]);
	dec[0x7] = (metadata[0x7] ^ metadata[0xB] ^ metadata[0x17]);
	dec[0x8] = (metadata[0xC] ^ metadata[0x0] ^ metadata[0x18]);
	dec[0x9] = (metadata[0xD] ^ metadata[0x1] ^ metadata[0x19]);
	dec[0xA] = (metadata[0xE] ^ metadata[0x2] ^ metadata[0x1A]);
	dec[0xB] = (metadata[0xF] ^ metadata[0x3] ^ metadata[0x1B]);
	dec[0xC] = (metadata[0x4] ^ metadata[0x0] ^ metadata[0x1C]);
	dec[0xD] = (metadata[0x5] ^ metadata[0x1] ^ metadata[0x1D]);
	dec[0xE] = (metadata[0x6] ^ metadata[0x2] ^ metadata[0x1E]);
	dec[0xF] = (metadata[0x7] ^ metadata[0x3] ^ metadata[0x1F]);

	u64 offset = read_from_ptr<be_t<u64>>(dec, 0);
	s32 length = read_from_ptr<be_t<s32>>(dec, 8);
	s32 compression_end = read_from_ptr<be_t<s32>>(dec, 12);

	return std::make_tuple(offset, length, compression_end);
}

u128 get_block_key(int block, const NPD_HEADER& npd)
{
	const u8 empty_key[0x10] = {};
	const u8* src_key = (npd.version <= 1) ? empty_key : npd.dev_hash;
	u128 dest_key{};
	std::memcpy(&dest_key, src_key, 0xC);

	const s32 swappedBlock = std::bit_cast<be_t<s32>>(block);
	std::memcpy(reinterpret_cast<u8*>(&dest_key) + 0xC, &swappedBlock, sizeof(swappedBlock));
	return dest_key;
}

// Block @block_num to @out, which has room for @out_room octets: it is read and decrypted there, or in @packed
// (@packed_room octets) first when it is to be unpacked.
// @in is at the beginning of the encrypted data, which may be offset if inside another file, but normally just the
// beginning of the file
// returns number of bytes written, -1 for error
static s64 decrypt_block(const fs::file& in, u8* out, usz out_room, u8* packed, usz packed_room, const EDAT_HEADER& edat, const NPD_HEADER& npd, const u8* crypt_key, u32 block_num, u32 total_blocks, bool verbose)
{
	// Get metadata info and setup buffers.
	const u64 metadata_section_size = ((edat.flags & EDAT_COMPRESSED_FLAG) != 0 || (edat.flags & EDAT_FLAG_0x20) != 0) ? 0x20 : 0x10;
	constexpr u64 metadata_offset = 0x100;

	u8 hash[0x10] = { 0 };
	u8 key_result[0x10] = { 0 };
	u8 hash_result[0x14] = { 0 };

	u64 offset = 0;
	u64 metadata_sec_offset = 0;
	u64 length = 0;
	s32 compression_end = 0;
	u8 empty_iv[0x10] = {};

	// Decrypt the metadata.
	if ((edat.flags & EDAT_COMPRESSED_FLAG) != 0)
	{
		metadata_sec_offset = metadata_offset + u64{block_num} * metadata_section_size;

		u8 metadata[0x20]{};

		in.read_at(metadata_sec_offset, metadata, 0x20);

		// If the data is compressed, decrypt the metadata.
		// NOTE: For NPD version 1 the metadata is not encrypted.
		if (npd.version <= 1)
		{
			offset = read_from_ptr<be_t<u64>>(metadata, 0x10);
			length = read_from_ptr<be_t<s32>>(metadata, 0x18);
			compression_end = read_from_ptr<be_t<s32>>(metadata, 0x1C);
		}
		else
		{
			std::tie(offset, length, compression_end) = dec_section(metadata);
		}

		std::memcpy(hash_result, metadata, 0x10);
	}
	else if ((edat.flags & EDAT_FLAG_0x20) != 0)
	{
		// If FLAG 0x20, the metadata precedes each data block.
		metadata_sec_offset = metadata_offset + u64{block_num} * (metadata_section_size + edat.block_size);

		u8 metadata[0x20]{};
		in.read_at(metadata_sec_offset, metadata, 0x20);

		std::memcpy(hash_result, metadata, 0x14);

		// If FLAG 0x20 is set, apply custom xor.
		for (int j = 0; j < 0x10; j++)
			hash_result[j] = metadata[j] ^ metadata[j + 0x10];

		offset = metadata_sec_offset + 0x20;
		length = edat.block_size;

		if ((block_num == (total_blocks - 1)) && (edat.file_size % edat.block_size))
			length = static_cast<s32>(edat.file_size % edat.block_size);
	}
	else
	{
		metadata_sec_offset = metadata_offset + u64{block_num} * metadata_section_size;

		in.read_at(metadata_sec_offset, hash_result, 0x10);

		offset = metadata_offset + u64{block_num} * edat.block_size + total_blocks * metadata_section_size;
		length = edat.block_size;

		if ((block_num == (total_blocks - 1)) && (edat.file_size % edat.block_size))
			length = static_cast<s32>(edat.file_size % edat.block_size);
	}

	const bool should_decompress = ((edat.flags & EDAT_COMPRESSED_FLAG) != 0) && compression_end;

	// Locate the real data.
	const usz pad_length = length;
	length = utils::align<usz>(pad_length, 0x10);

	u8* const block = should_decompress ? packed : out;

	// (the length of a compressed block is the file's word for it)
	if (length < pad_length || length > (should_decompress ? packed_room : out_room))
	{
		if (verbose)
		{
			edat_log.error("Block at offset 0x%llx is larger than the file's blocks (0x%llx)!", offset, pad_length);
		}

		return -1;
	}

	std::memset(hash, 0, 0x10);
	std::memset(key_result, 0, 0x10);

	// (zeros for what the file does not have: the end of the last block can be missing)
	if (const u64 got = std::min<u64>(in.read_at(offset, block, length), length); got < length)
	{
		std::memset(block + got, 0, length - got);
	}

	// Generate a key for the current block.
	auto b_key = get_block_key(block_num, npd);

	// Encrypt the block key with the crypto key.
	aesecb128_encrypt(crypt_key, reinterpret_cast<u8*>(&b_key), key_result);

	if ((edat.flags & EDAT_FLAG_0x10) != 0)
	{
		aesecb128_encrypt(crypt_key, key_result, hash);  // If FLAG 0x10 is set, encrypt again to get the final hash.
	}
	else
	{
		std::memcpy(hash, key_result, 0x10);
	}

	// Setup the crypto and hashing mode based on the extra flags.
	int crypto_mode = ((edat.flags & EDAT_FLAG_0x02) == 0) ? 0x2 : 0x1;
	int hash_mode;

	if ((edat.flags & EDAT_FLAG_0x10) == 0)
		hash_mode = 0x02;
	else if ((edat.flags & EDAT_FLAG_0x20) == 0)
		hash_mode = 0x04;
	else
		hash_mode = 0x01;

	if ((edat.flags & EDAT_ENCRYPTED_KEY_FLAG) != 0)
	{
		crypto_mode |= 0x10000000;
		hash_mode |= 0x10000000;
	}

	if ((edat.flags & EDAT_DEBUG_DATA_FLAG) != 0)
	{
		// The data as it is in the file, without the header or the footer
	}
	else
	{
		// IV is null if NPD version is 1 or 0.
		const u8* iv = (npd.version <= 1) ? empty_iv : npd.digest;

		// Call main crypto routine on this data block.
		if (!decrypt_in_place(hash_mode, crypto_mode, (npd.version == 4), block, length, key_result, iv, hash, hash_result))
		{
			if (verbose)
			{
				edat_log.error("Block at offset 0x%llx has invalid hash!", offset);
			}

			return -1;
		}
	}

	// Apply additional de-compression if needed and write the decrypted data.
	if (should_decompress)
	{
		const int res = edat_lz_decode(out, std::min<usz>(out_room, edat.block_size), packed, length);

		if (res < 0 && verbose)
		{
			edat_log.error("Decompression failed!");
		}

		return res;
	}

	return pad_length;
}

bool validate_dev_klic(const u8* klicensee, const NPD_HEADER& npd)
{
	if ((npd.license & 0x3) != 0x3)
	{
		return true;
	}

	u8 dev[0x60]{};

	// Build the dev buffer (first 0x60 bytes of NPD header in big-endian).
	std::memcpy(dev, &npd, 0x60);

	// Fix endianness.
	s32 version = std::bit_cast<be_t<s32>>(npd.version);
	s32 license = std::bit_cast<be_t<s32>>(npd.license);
	s32 type = std::bit_cast<be_t<s32>>(npd.type);
	std::memcpy(dev + 0x4, &version, 4);
	std::memcpy(dev + 0x8, &license, 4);
	std::memcpy(dev + 0xC, &type, 4);

	// Check for an empty dev_hash (can't validate if devklic is nullptr);
	u128 klic;
	std::memcpy(&klic, klicensee, sizeof(klic));

	// Generate klicensee xor key.
	u128 key = klic ^ std::bit_cast<u128>(NP_OMAC_KEY_2);

	// Hash with generated key and compare with dev_hash.
	return cmac_hash_compare(reinterpret_cast<u8*>(&key), 0x10, dev, 0x60, npd.dev_hash, 0x10);
}

bool validate_npd_hashes(std::string_view file_name, const u8* klicensee, const NPD_HEADER& npd, const EDAT_HEADER& edat, bool verbose)
{
	// Ignore header validation in DEBUG data.
	if (edat.flags & EDAT_DEBUG_DATA_FLAG)
	{
		return true;
	}

	if (!validate_dev_klic(klicensee, npd))
	{
		return false;
	}

	if (file_name.empty())
	{
		return true;
	}

	const usz buf_len = 0x30 + file_name.size();

	std::unique_ptr<u8[]> buf(new u8[buf_len]);
	std::unique_ptr<u8[]> buf_lower(new u8[buf_len]);
	std::unique_ptr<u8[]> buf_upper(new u8[buf_len]);

	// Build the title buffer (content_id + file_name).
	std::memcpy(buf.get(), npd.content_id, 0x30);
	std::memcpy(buf.get() + 0x30, file_name.data(), file_name.size());

	std::memcpy(buf_lower.get(), buf.get(), buf_len);
	std::memcpy(buf_upper.get(), buf.get(), buf_len);

	const auto buf_span = std::span(buf.get(), buf.get() + buf_len);
	const auto it = std::find(buf_span.rbegin(), buf_span.rend() - 0x30, '.');
	for (usz i = std::distance(it, buf_span.rend()) - 1; i < buf_len; ++i)
	{
		const u8 c = buf[i];
		buf_upper[i] = utils::toupper(c);
		buf_lower[i] = utils::tolower(c);
	}

	// Hash with NPDRM_OMAC_KEY_3 and compare with title_hash.
	// Try to ignore case sensivity with file extension
	const bool title_hash_result =
		cmac_hash_compare(const_cast<u8*>(NP_OMAC_KEY_3), 0x10, buf.get(), buf_len, npd.title_hash, 0x10) ||
		cmac_hash_compare(const_cast<u8*>(NP_OMAC_KEY_3), 0x10, buf_lower.get(), buf_len, npd.title_hash, 0x10) ||
		cmac_hash_compare(const_cast<u8*>(NP_OMAC_KEY_3), 0x10, buf_upper.get(), buf_len, npd.title_hash, 0x10);

	if (verbose)
	{
		if (title_hash_result)
			edat_log.notice("NPD title hash is valid!");
		else
			edat_log.warning("NPD title hash is invalid!");
	}

	return title_hash_result;
}

void read_npd_edat_header(const fs::file* input, NPD_HEADER& NPD, EDAT_HEADER& EDAT)
{
	u8 npd_header[0x80]{};
	u8 edat_header[0x10]{};

	usz pos = input->pos();
	pos += input->read_at(pos, npd_header, sizeof(npd_header));
	input->read_at(pos, edat_header, sizeof(edat_header));

	std::memcpy(&NPD.magic, npd_header, 4);
	NPD.version = read_from_ptr<be_t<s32>>(npd_header, 4);
	NPD.license = read_from_ptr<be_t<s32>>(npd_header, 8);
	NPD.type = read_from_ptr<be_t<s32>>(npd_header, 12);
	std::memcpy(NPD.content_id, &npd_header[16], 0x30);
	std::memcpy(NPD.digest, &npd_header[64], 0x10);
	std::memcpy(NPD.title_hash, &npd_header[80], 0x10);
	std::memcpy(NPD.dev_hash, &npd_header[96], 0x10);
	NPD.activate_time = read_from_ptr<be_t<s64>>(npd_header, 112);
	NPD.expire_time = read_from_ptr<be_t<s64>>(npd_header, 120);

	EDAT.flags = read_from_ptr<be_t<s32>>(edat_header, 0);
	EDAT.block_size = read_from_ptr<be_t<u32>>(edat_header, 4);
	EDAT.file_size = read_from_ptr<be_t<u64>>(edat_header, 8);
}

u128 GetEdatRifKeyFromRapFile(const fs::file& rap_file)
{
	u128 rapkey{};
	u128 rifkey{};

	rap_file.read<u128>(rapkey);

	rap_to_rif(reinterpret_cast<const u8*>(&rapkey), reinterpret_cast<u8*>(&rifkey));

	return rifkey;
}

bool VerifyEDATHeaderWithKLicense(const fs::file& input, std::string_view input_file_name, const u8* custom_klic, NPD_HEADER* npd_out)
{
	// Setup NPD and EDAT/SDAT structs.
	NPD_HEADER NPD;
	EDAT_HEADER EDAT;

	// Read in the NPD and EDAT/SDAT headers.
	read_npd_edat_header(&input, NPD, EDAT);

	if (NPD.magic != "NPD\0"_u32)
	{
		edat_log.error("%s has invalid NPD header or already decrypted.", input_file_name);
		return false;
	}

	if ((EDAT.flags & SDAT_FLAG) == SDAT_FLAG)
	{
		edat_log.error("SDATA file given to edat function");
		return false;
	}

	// Perform header validation (EDAT only).
	char real_file_name[CRYPTO_MAX_PATH]{};
	extract_file_name(input_file_name, real_file_name);
	if (!validate_npd_hashes(real_file_name, custom_klic, NPD, EDAT, false))
	{
		edat_log.error("NPD hash validation failed!");
		return false;
	}

	if (npd_out)
	{
		*npd_out = NPD;
	}

	return true;
}

// Decrypts full file
fs::file DecryptEDAT(const fs::file& input, const std::string& input_file_name, int mode, u8 *custom_klic)
{
	if (!input)
	{
		return {};
	}

	// Prepare the files.
	input.seek(0);

	// Set DEVKLIC
	u128 devklic{};

	// Select the EDAT key mode.
	switch (mode)
	{
	case 0:
		break;
	case 1:
		memcpy(&devklic, NP_KLIC_FREE, 0x10);
		break;
	case 2:
		memcpy(&devklic, NP_OMAC_KEY_2, 0x10);
		break;
	case 3:
		memcpy(&devklic, NP_OMAC_KEY_3, 0x10);
		break;
	case 4:
		memcpy(&devklic, NP_KLIC_KEY, 0x10);
		break;
	case 5:
		memcpy(&devklic, NP_PSX_KEY, 0x10);
		break;
	case 6:
		memcpy(&devklic, NP_PSP_KEY_1, 0x10);
		break;
	case 7:
		memcpy(&devklic, NP_PSP_KEY_2, 0x10);
		break;
	case 8:
	{
		if (custom_klic)
			memcpy(&devklic, custom_klic, 0x10);
		else
		{
			edat_log.error("Invalid custom klic!");
			return fs::file{};
		}
		break;
	}
	default:
		edat_log.error("Invalid mode!");
		return fs::file{};
	}

	// Delete the bad output file if any errors arise.
	auto data = std::make_unique<EDATADecrypter>(input, devklic, input_file_name, false);

	if (!data->ReadHeader())
	{
		return fs::file{};
	}

	fs::file output;
	output.reset(std::move(data));

	return output;
}

bool EDATADecrypter::ReadHeader(bool verbose)
{
	edata_file.seek(0);

	// Read in the NPD and EDAT/SDAT headers.
	read_npd_edat_header(&edata_file, npdHeader, edatHeader);

	if (npdHeader.magic != "NPD\0"_u32)
	{
		edat_log.error("Not an NPDRM file");
		return false;
	}

	// Check for SDAT flag.
	if ((edatHeader.flags & SDAT_FLAG) == SDAT_FLAG)
	{
		// Generate SDAT key.
		dec_key = std::bit_cast<u128>(npdHeader.dev_hash) ^ std::bit_cast<u128>(SDAT_KEY);
	}
	else
	{
		char real_file_name[CRYPTO_MAX_PATH]{};
		extract_file_name(m_file_name, real_file_name);

		// A klicensee that does not match the header decrypts nothing, so there is nothing to carry on with.
		// DEBUG data carries no key at all, hence the exception
		if (!(edatHeader.flags & EDAT_DEBUG_DATA_FLAG) && !validate_dev_klic(reinterpret_cast<const u8*>(&dec_key), npdHeader))
		{
			if (verbose)
			{
				edat_log.error("Invalid klicensee for this file!");
			}

			return false;
		}

		// Beyond the key, this checks the title hash, taken over the name the file was packaged with: a file
		// renamed since then decrypts all the same, so a mismatch is only worth a warning
		if (!validate_npd_hashes(real_file_name, reinterpret_cast<const u8*>(&dec_key), npdHeader, edatHeader, false))
		{
			if (verbose)
			{
				edat_log.warning("NPD title hash is invalid!");
			}
		}

		// Select EDAT key.
		if (m_is_key_final)
		{
			// Already provided
		}
		// Type 3: Use supplied dec_key.
		else if ((npdHeader.license & 0x3) == 0x3)
		{
			//
		}
		// Type 2: Use key from RAP file (RIF key). (also used for type 1 at the moment)
		else 
		{
			const std::string rap_path = rpcs3::utils::get_rap_file_path(npdHeader.get_content_id());

			if (fs::file rap{rap_path}; rap && rap.size() >= sizeof(dec_key))
			{
				dec_key = GetEdatRifKeyFromRapFile(rap);
			}

			// Make sure we don't have an empty RIF key.
			if (!dec_key)
			{
				edat_log.error("A valid RAP file is needed for this EDAT file! (content id '%s', license=%d, expected '%s')",
					npdHeader.get_content_id(), npdHeader.license, rap_path);
				return false;
			}

			edat_log.trace("RIFKEY: %s", std::bit_cast<be_t<u128>>(dec_key));
		}
	}

	edata_file.seek(0);


	file_size = edatHeader.file_size;
	total_blocks = (edatHeader.block_size == 0) ? 0 : ::narrow<u32>(utils::aligned_div(edatHeader.file_size, edatHeader.block_size));

	// Try decrypting the first block instead
	u8 data_sample[1];

	if (file_size && !ReadData(0, data_sample, 1, verbose))
	{
		if (verbose)
		{
			edat_log.error("NPDRM ReadData() failed!");
		}

		return false;
	}

	return true;
}

// @count whole blocks from @first_block of a file that is not compressed and has its hashes in one place, straight
// into @out (@length octets: the blocks' data, each a multiple of 16 octets). The hashes of all the blocks are one
// read, their data - which lies end to end in the file - is one read into the reader's own buffer, and each block is
// checked and decrypted where it lies. No buffer is made and nothing is copied. The keys, modes and checks are
// decrypt_block's
bool EDATADecrypter::ReadWholeBlocks(u32 first_block, u32 count, u8* out, u64 length, bool verbose)
{
	constexpr u64 metadata_section_size = 0x10;
	constexpr u64 metadata_offset = 0x100;

	u8 metadata[max_whole_blocks * 0x10];
	ensure(count && count <= max_whole_blocks);

	edata_file.read_at(metadata_offset + u64{first_block} * metadata_section_size, metadata, count * metadata_section_size);
	edata_file.read_at(metadata_offset + u64{first_block} * edatHeader.block_size + total_blocks * metadata_section_size, out, length);

	int crypto_mode = ((edatHeader.flags & EDAT_FLAG_0x02) == 0) ? 0x2 : 0x1;
	int hash_mode = ((edatHeader.flags & EDAT_FLAG_0x10) == 0) ? 0x02 : 0x04;

	if ((edatHeader.flags & EDAT_ENCRYPTED_KEY_FLAG) != 0)
	{
		crypto_mode |= 0x10000000;
		hash_mode |= 0x10000000;
	}

	if ((edatHeader.flags & EDAT_DEBUG_DATA_FLAG) != 0)
	{
		// The data as it is in the file
		return true;
	}

	const u8 empty_iv[0x10] = {};
	const u8* const crypt_key = reinterpret_cast<const u8*>(&dec_key);

	// IV is null if NPD version is 1 or 0.
	const u8* const iv = (npdHeader.version <= 1) ? empty_iv : npdHeader.digest;

	for (u32 b = 0; b < count; b++)
	{
		const u32 block_num = first_block + b;
		const u64 block_length = (block_num == total_blocks - 1 && edatHeader.file_size % edatHeader.block_size) ? edatHeader.file_size % edatHeader.block_size : u64{edatHeader.block_size};

		u8 hash[0x10] = {};
		u8 key_result[0x10] = {};
		u8 hash_result[0x14] = {};
		std::memcpy(hash_result, metadata + b * metadata_section_size, 0x10);

		// Generate a key for the current block and encrypt it with the crypto key.
		auto b_key = get_block_key(block_num, npdHeader);
		aesecb128_encrypt(crypt_key, reinterpret_cast<u8*>(&b_key), key_result);

		if ((edatHeader.flags & EDAT_FLAG_0x10) != 0)
		{
			aesecb128_encrypt(crypt_key, key_result, hash); // If FLAG 0x10 is set, encrypt again to get the final hash.
		}
		else
		{
			std::memcpy(hash, key_result, 0x10);
		}

		if (!decrypt_in_place(hash_mode, crypto_mode, (npdHeader.version == 4), out, block_length, key_result, iv, hash, hash_result))
		{
			if (verbose)
			{
				edat_log.error("Block at offset 0x%llx has invalid hash!", metadata_offset + u64{block_num} * edatHeader.block_size + total_blocks * metadata_section_size);
			}

			return false;
		}

		out += block_length;
	}

	return true;
}

u64 EDATADecrypter::ReadData(u64 pos, u8* data, u64 size, bool verbose)
{
	size = std::min<u64>(size, pos > edatHeader.file_size ? 0 : edatHeader.file_size - pos);

	if (!size || !edatHeader.block_size)
	{
		return 0;
	}

	// Now we need to offset things to account for the actual 'range' requested
	const u64 startOffset = pos % edatHeader.block_size;

	const u64 num_blocks = utils::aligned_div(startOffset + size, edatHeader.block_size);

	// Find and decrypt block range covering pos + size
	const u32 starting_block = ::narrow<u32>(pos / edatHeader.block_size);
	const u32 ending_block = ::narrow<u32>(std::min<u64>(starting_block + num_blocks, total_blocks));

	u64 writeOffset = 0;

	// With flag 0x20 each block's hash is in front of it, and it is made of two halves
	const bool plain = (edatHeader.flags & (EDAT_COMPRESSED_FLAG | EDAT_FLAG_0x20)) == 0;

	const usz packed_room = (edatHeader.flags & EDAT_COMPRESSED_FLAG) ? usz{edatHeader.block_size} + 64 : 0;

	// The last block that was decrypted, and room for the next: taken when it is needed
	edat_kept* kept = nullptr;

	// The data of block @n: all blocks but the last are full
	const auto block_length = [&](u32 n) -> u64
	{
		return (n == total_blocks - 1 && edatHeader.file_size % edatHeader.block_size) ? edatHeader.file_size % edatHeader.block_size : u64{edatHeader.block_size};
	};

	for (u32 i = starting_block; i < ending_block; i++)
	{
		// Blocks that are wanted whole go straight into the reader's buffer, as many at a time as follow each other
		if (plain && (i != starting_block || !startOffset))
		{
			u32 count = 0;
			u64 length = 0;

			for (; count < max_whole_blocks && i + count < ending_block; count++)
			{
				const u64 next = block_length(i + count);

				if (!next || next % 16 || size - writeOffset - length < next)
				{
					break;
				}

				length += next;
			}

			if (count)
			{
				if (!ReadWholeBlocks(i, count, data + writeOffset, length, verbose))
				{
					if (verbose)
					{
						edat_log.error("Error Decrypting data");
					}

					edat_kept_give(&m_kept, kept);
					return 0;
				}

				writeOffset += length;
				i += count - 1;
				continue;
			}
		}

		if (!kept && !(kept = edat_kept_take(&m_kept, usz{edatHeader.block_size} + 64, packed_room)))
		{
			edat_log.error("No memory for a block of 0x%x", edatHeader.block_size);
			return 0;
		}

		const usz skip_start = (i == starting_block ? startOffset : 0);
		const bool is_kept = kept->kept_length && kept->kept_number == i;

		// (a whole one is not kept: the reader has it)
		const bool direct = !is_kept && !skip_start && size - writeOffset >= edatHeader.block_size && edatHeader.block_size % 16 == 0;

		u8* const block = direct ? data + writeOffset : kept->kept_block;
		u64 res = kept->kept_length;

		if (!is_kept)
		{
			if (!direct)
			{
				kept->kept_length = 0;
			}

			res = decrypt_block(edata_file, block, direct ? usz{edatHeader.block_size} : kept->kept_room, kept->kept_packed, kept->kept_packed_room, edatHeader, npdHeader, reinterpret_cast<u8*>(&dec_key), i, total_blocks, verbose);

			if (res == umax)
			{
				if (verbose)
				{
					edat_log.error("Error Decrypting data");
				}

				edat_kept_give(&m_kept, kept);
				return 0;
			}

			if (!direct)
			{
				kept->kept_length = res;
				kept->kept_number = i;
			}
		}

		if (skip_start >= res)
		{
			break;
		}

		const usz end_pos = (i != total_blocks - 1 ? edatHeader.block_size : (edatHeader.file_size - 1) % edatHeader.block_size + 1);
		const usz read_end = std::min<usz>(res, i == ending_block - 1 ? std::min<usz>(end_pos, (startOffset + size - 1) % edatHeader.block_size + 1) : end_pos);

		if (!direct)
		{
			std::memcpy(data + writeOffset, block + skip_start, read_end - skip_start);
		}

		writeOffset += read_end - skip_start;
	}

	edat_kept_give(&m_kept, kept);
	return writeOffset;
}
