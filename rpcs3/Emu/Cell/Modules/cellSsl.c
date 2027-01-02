/* cellSsl: the console's SSL, of which a game gets the certificates the
 * console has, and no more yet. C89. */

#include <stdio.h>
#include <string.h>

#include <retro_atomic.h>

#include "../hle_module.h"

#define SSL_ERROR_NOT_INITIALIZED     0x80740001u
#define SSL_ERROR_ALREADY_INITIALIZED 0x80740002u
#define SSL_ERROR_NO_BUFFER           0x80740004u
#define SSL_ERROR_INVALID_CERTIFICATE 0x80740005u

/* Taken by one cellSslInit and given back by one cellSslEnd */
static retro_atomic_int_t s_ssl_open;

static void ssl_reset(void)
{
   retro_atomic_store_release_int(&s_ssl_open, 0);
}

/* What cellHttp asks: the console's own answer is not known, and is no */
int cell_ssl_is_initd(void)
{
   return 0;
}

static uint64_t ssl_is_initd(const struct hle_caller *call)
{
   (void)call;
   return 0;
}

static uint64_t cellSslInit(const struct hle_caller *call)
{
   (void)call;
   return retro_atomic_cas_int(&s_ssl_open, 0, 1) ? 0 : HLE_RESULT(SSL_ERROR_ALREADY_INITIALIZED);
}

static uint64_t cellSslEnd(const struct hle_caller *call)
{
   (void)call;
   return retro_atomic_cas_int(&s_ssl_open, 1, 0) ? 0 : HLE_RESULT(SSL_ERROR_NOT_INITIALIZED);
}

/* ---- the certificates the console has, CA01.cer to CA58.cer ---- */

#define SSL_CERTIFICATES 58

/* Those from 6 to 23 are not in their files in the order of their numbers,
 * when the set that number 6 is of is asked for */
#define SSL_CERT_BALTIMORE    6
#define SSL_CERT_CLASS3_G2_V2 13
#define SSL_CERT_CLASS_SS_V4  15
#define SSL_CERT_ENTRUST_NET  18
#define SSL_CERT_GTE_GLOBAL   23

static void ssl_certificate_path(char *path, int number, int with_baltimore)
{
   if (with_baltimore && number >= SSL_CERT_BALTIMORE && number <= SSL_CERT_GTE_GLOBAL)
   {
      if (number == SSL_CERT_BALTIMORE)
         number = SSL_CERT_GTE_GLOBAL;
      else if (number == SSL_CERT_CLASS3_G2_V2)
         number = SSL_CERT_BALTIMORE;
      else if (number == SSL_CERT_ENTRUST_NET)
         number = SSL_CERT_CLASS_SS_V4;
      else
         number--;
   }
   sprintf(path, "/dev_flash/data/cert/CA%02d.cer", number);
}

/* Which to load (a bit each, the lowest for number 1), where to, how much
 * room there is, and where to say how much they take: with that given,
 * nothing is loaded */
static uint64_t cellSslCertificateLoader(const struct hle_caller *call)
{
   const uint64_t which    = call->hle_gpr[0];
   const uint32_t buffer   = HLE_ARG32(call, 1);
   const uint32_t room     = HLE_ARG32(call, 2);
   const uint32_t required = HLE_ARG32(call, 3);
   const int with_baltimore = (int)((which >> (SSL_CERT_BALTIMORE - 1)) & 1);
   uint32_t at = 0;
   int number;

   if (!required && room)
      memset(call->hle_memory + buffer, 0, room - 1);

   for (number = 1; number <= SSL_CERTIFICATES; number++)
   {
      char path[64];
      int64_t size;

      if (!((which >> (number - 1)) & 1))
         continue;
      ssl_certificate_path(path, number, with_baltimore);
      size = hle_file_size(path);
      if (size < 0)
      {
         char said[160];
         sprintf(said, "Can't find certificate file %s, do you have the PS3 firmware installed?", path);
         hle_log_error(said);
         continue;
      }
      /* no more than there is room for */
      if (!required && at < room)
         hle_file_read(path, call->hle_memory + buffer + at, room - at);
      at += (uint32_t)size;
   }

   if (required)
      hle_store32(call, required, at);
   return 0;
}

/* ---- what is asked of a certificate: there is none to ask ---- */

/* A line's number: which arguments are a certificate or a name in one, and
 * which are where to put something */
#define SSL_CERTIFICATE(mask) ((uint32_t)(mask))
#define SSL_BUFFERS(mask)     ((uint32_t)(mask) << 8)

static uint64_t ssl_certificate(const struct hle_caller *call)
{
   const uint32_t data = call->hle_line->hle_data;
   unsigned n;

   if (!retro_atomic_load_acquire_int(&s_ssl_open))
      return HLE_RESULT(SSL_ERROR_NOT_INITIALIZED);
   for (n = 0; n < 8; n++)
      if (((data >> n) & 1) && !HLE_ARG32(call, n))
         return HLE_RESULT(SSL_ERROR_INVALID_CERTIFICATE);
   for (n = 0; n < 8; n++)
      if (((data >> (8 + n)) & 1) && !HLE_ARG32(call, n))
         return HLE_RESULT(SSL_ERROR_NO_BUFFER);
   return 0;
}

static const struct hle_function_info cellSsl_functions[] =
{
   HLE_CHECKED(cellSslInit, "pool=*0x%1x, poolSize=%2d", cellSslInit, HLE_LOG_TODO, 0),
   HLE_CHECKED(cellSslEnd, "", cellSslEnd, HLE_LOG_TODO, 0),
   HLE_TODO(cellSslGetMemoryInfo, ""),
   HLE_CHECKED(cellSslCertificateLoader, "flag=%1lu, buffer=*0x%2x, size=%3u, required=*0x%4x", cellSslCertificateLoader, HLE_LOG_TRACE, 0),
   HLE_CHECKED(cellSslCertGetSerialNumber, "sslCert=*0x%1x, sboData=**0x%2x, sboLength=*0x%3x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x6)),
   HLE_CHECKED(cellSslCertGetPublicKey, "sslCert=*0x%1x, sboData=**0x%2x, sboLength=*0x%3x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x6)),
   HLE_CHECKED(cellSslCertGetRsaPublicKeyModulus, "sslCert=*0x%1x, sboData=**0x%2x, sboLength=*0x%3x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x6)),
   HLE_CHECKED(cellSslCertGetRsaPublicKeyExponent, "sslCert=*0x%1x, sboData=**0x%2x, sboLength=*0x%3x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x6)),
   HLE_CHECKED(cellSslCertGetNotBefore, "sslCert=*0x%1x, begin=*0x%2x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x2)),
   HLE_CHECKED(cellSslCertGetNotAfter, "sslCert=*0x%1x, limit=*0x%2x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x2)),
   HLE_CHECKED(cellSslCertGetSubjectName, "sslCert=*0x%1x, certName=**0x%2x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x2)),
   HLE_CHECKED(cellSslCertGetIssuerName, "sslCert=*0x%1x, certName=**0x%2x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x2)),
   HLE_CHECKED(cellSslCertGetNameEntryCount, "certName=*0x%1x, entryCount=*0x%2x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x2)),
   HLE_CHECKED(cellSslCertGetNameEntryInfo, "certName=*0x%1x, entryNum=%2d, oidName=**0x%3x, value=**0x%4x, valueLength=*0x%5x, flag=0x%6x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x1c)),
   HLE_CHECKED(cellSslCertGetMd5Fingerprint, "sslCert=*0x%1x, buf=*0x%2x, plen=*0x%3x", ssl_certificate, HLE_LOG_TODO, SSL_CERTIFICATE(0x1) | SSL_BUFFERS(0x6)),
   HLE_TODO(_cellSslConvertCipherId, ""),
   HLE_TODO(_cellSslConvertSslVersion, ""),
   HLE_CHECKED(_cellSslIsInitd, "", ssl_is_initd, HLE_LOG_TODO, 0),
   HLE_TODO(_cellSslPemReadPrivateKey, ""),
   HLE_TODO(_cellSslPemReadX509, ""),
   HLE_TODO(BER_read_item, ""),
   HLE_TODO(BIO_ctrl, ""),
   HLE_TODO(BIO_dump, ""),
   HLE_TODO(BIO_free, ""),
   HLE_TODO(BIO_get_cb_arg, ""),
   HLE_TODO(BIO_get_retry_reason, ""),
   HLE_TODO(BIO_new_mem, ""),
   HLE_TODO(BIO_new_socket, ""),
   HLE_TODO(BIO_printf, ""),
   HLE_TODO(BIO_ptr_ctrl, ""),
   HLE_TODO(BIO_set_cb_arg, ""),
   HLE_TODO(ERR_clear_error, ""),
   HLE_TODO(ERR_get_error, ""),
   HLE_TODO(ERR_error_string, ""),
   HLE_TODO(ERR_func_error_string, ""),
   HLE_TODO(ERR_peek_error, ""),
   HLE_TODO(EVP_PKEY_free, ""),
   HLE_TODO(R_time, ""),
   HLE_TODO(R_time_cmp, ""),
   HLE_TODO(R_time_export, ""),
   HLE_TODO(R_time_free, ""),
   HLE_TODO(R_time_import, ""),
   HLE_TODO(R_time_new, ""),
   HLE_TODO(SSL_CIPHER_description, ""),
   HLE_TODO(SSL_CIPHER_get_bits, ""),
   HLE_TODO(SSL_CIPHER_get_id, ""),
   HLE_TODO(SSL_CIPHER_get_name, ""),
   HLE_TODO(SSL_CIPHER_get_version, ""),
   HLE_TODO(SSL_CTX_ctrl, ""),
   HLE_TODO(SSL_CTX_free, ""),
   HLE_TODO(SSL_CTX_new, ""),
   HLE_TODO(SSL_CTX_set_app_verify_cb, ""),
   HLE_TODO(SSL_CTX_set_info_cb, ""),
   HLE_TODO(SSL_CTX_set_options, ""),
   HLE_TODO(SSL_CTX_set_verify_mode, ""),
   HLE_TODO(SSL_CTX_use_certificate, ""),
   HLE_TODO(SSL_CTX_use_PrivateKey, ""),
   HLE_TODO(SSL_SESSION_free, ""),
   HLE_TODO(SSL_alert_desc_string_long, ""),
   HLE_TODO(SSL_alert_type_string_long, ""),
   HLE_TODO(SSL_clear, ""),
   HLE_TODO(SSL_do_handshake, ""),
   HLE_TODO(SSL_free, ""),
   HLE_TODO(SSL_get_current_cipher, ""),
   HLE_TODO(SSL_get_error, ""),
   HLE_TODO(SSL_get_rbio, ""),
   HLE_TODO(SSL_get_version, ""),
   HLE_TODO(SSL_new, ""),
   HLE_TODO(SSL_peek, ""),
   HLE_TODO(SSL_read, ""),
   HLE_TODO(SSL_set_bio, ""),
   HLE_TODO(SSL_set_connect_state, ""),
   HLE_TODO(SSL_set_session, ""),
   HLE_TODO(SSL_set_ssl_method, ""),
   HLE_TODO(SSL_shutdown, ""),
   HLE_TODO(SSL_state, ""),
   HLE_TODO(SSL_state_string_long, ""),
   HLE_TODO(SSL_version, ""),
   HLE_TODO(SSL_want, ""),
   HLE_TODO(SSL_write, ""),
   HLE_TODO(SSLCERT_free, ""),
   HLE_TODO(SSLCERT_from_binary, ""),
   HLE_TODO(SSLCERT_check_private_key, ""),
   HLE_TODO(SSLCERT_get_basic_constraints_int, ""),
   HLE_TODO(SSLCERT_get_extension, ""),
   HLE_TODO(SSLCERT_get_issuer_name, ""),
   HLE_TODO(SSLCERT_get_notAfter, ""),
   HLE_TODO(SSLCERT_get_notBefore, ""),
   HLE_TODO(SSLCERT_get_pubkey, ""),
   HLE_TODO(SSLCERT_get_subject_name, ""),
   HLE_TODO(SSLCERT_NAME_cmp, ""),
   HLE_TODO(SSLCERT_NAME_ENTRY_get_info, ""),
   HLE_TODO(SSLCERT_NAME_get_entry, ""),
   HLE_TODO(SSLCERT_NAME_get_entry_count, ""),
   HLE_TODO(SSLCERT_NAME_oneline, ""),
   HLE_TODO(SSLCERT_OID_to_string, ""),
   HLE_TODO(SSLCERT_verify, ""),
   HLE_TODO(SSLv3_client_method, ""),
   HLE_TODO(TLSv1_client_method, "")
};

HLE_MODULE_STATE(cellSsl, cellSsl_functions, ssl_reset);
