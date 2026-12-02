/*
OpenFrame: the operating system's verdict on the control channel's server certificate (CU-17tkuw698jx).

In OpenFrame mode the agent refuses a server whose certificate the OS trust store does not accept for
the host it connected to. The check uses the same parameters the OpenFrame client uses for its own
HTTPS (native-tls: schannel on Windows, Security.framework on macOS), so the agent accepts exactly the
servers the client accepts.

The OS check can take seconds on Windows (network fetches), so it never runs on the chain thread:
- a verdict is cached per host and chain: trusted for OPENFRAME_TLS_CHECK_TRUSTED_TTL_MS, not trusted
  for OPENFRAME_TLS_CHECK_REFUSED_TTL_MS, so a fixed trust store is seen soon;
- otherwise the check runs on a worker thread, one at a time, and the caller waits up to
  OPENFRAME_TLS_CHECK_WAIT_MS for it; a slower check returns Pending and the caller retries once it
  is done (OpenFrameTlsCheck_Running); each Pending in a row doubles the next wait, up to 8x;
- a check still running after OPENFRAME_TLS_CHECK_OVERDUE_MS is given up (its worker frees it when
  it returns) and the next connection starts a new one;
- a trusted verdict never outlives the leaf certificate's notAfter; past its TTL but before notAfter it
  is still returned while a new check of the same chain runs in the background, so nobody waits for it.

At most OPENFRAME_TLS_CHECK_MAX_LOGGED verdict lines per process, then one line and silence.
No verdict line contains "Connection FAILED"; the caller prints that line when it refuses.
Other platforms: not supported (OpenFrameTlsCheck_Supported returns 0).
*/

#ifndef OPENFRAME_TLS_CHECK_H
#define OPENFRAME_TLS_CHECK_H

#ifndef MICROSTACK_NOTLS
#include <stddef.h>
#include <openssl/x509.h>

#define OPENFRAME_TLS_CHECK_REASON_MAX 64
#define OPENFRAME_TLS_CHECK_MAX_LOGGED 8
#ifndef OPENFRAME_TLS_CHECK_WAIT_MS
#define OPENFRAME_TLS_CHECK_WAIT_MS 250ULL
#endif
#ifndef OPENFRAME_TLS_CHECK_OVERDUE_MS
#define OPENFRAME_TLS_CHECK_OVERDUE_MS 300000ULL
#endif
#ifndef OPENFRAME_TLS_CHECK_TRUSTED_TTL_MS
#define OPENFRAME_TLS_CHECK_TRUSTED_TTL_MS (12ULL * 3600ULL * 1000ULL)
#endif
#define OPENFRAME_TLS_CHECK_REFUSED_TTL_MS 60000ULL

typedef enum
{
	OpenFrameTlsCheck_Trusted = 0,
	OpenFrameTlsCheck_NotTrusted = 1,	// the OS refused the certificate; reason holds its error code
	OpenFrameTlsCheck_Error = 2,		// no verdict (bad input, API failure); refuse as well
	OpenFrameTlsCheck_Pending = 3		// the check still runs; retry once OpenFrameTlsCheck_Running is 0
} OpenFrameTlsCheck_Verdict;

// Receives one complete log line (no trailing newline), on the chain thread or the worker thread.
typedef void(*OpenFrameTlsCheck_LogSink)(const char *line);

// 1 on Windows and macOS, 0 elsewhere.
int OpenFrameTlsCheck_Supported(void);

// Chain thread only. leaf: the server's certificate; others: the chain as the server sent it (a copy
// of the leaf in it is skipped). host: the name the agent connected to (the SNI). Both are only read
// during the call. reason receives a short code for NotTrusted and Error, and is empty otherwise.
OpenFrameTlsCheck_Verdict OpenFrameTlsCheck_Verify(X509 *leaf, STACK_OF(X509) *others, const char *host, char *reason, size_t reasonLen, OpenFrameTlsCheck_LogSink log);

// Chain thread only. 1 while a check started by OpenFrameTlsCheck_Verify runs and is not overdue.
int OpenFrameTlsCheck_Running(void);

#endif
#endif
