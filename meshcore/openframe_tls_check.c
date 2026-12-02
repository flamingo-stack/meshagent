/*
OpenFrame: the OS verdict on the control channel's server certificate. See openframe_tls_check.h.
*/

#ifndef MICROSTACK_NOTLS

// Platform headers first: wincrypt.h must come before the OpenSSL headers (openssl/types.h
// undefines its X509_NAME and friends).
#if defined(WIN32)
#include <windows.h>
#include <wincrypt.h>
#define OPENFRAME_TLS_CHECK_SUPPORTED 1
#elif defined(__APPLE__)
#include <pthread.h>
#include <time.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#define OPENFRAME_TLS_CHECK_SUPPORTED 1
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/evp.h>
#include <openssl/x509.h>

#include "openframe_tls_check.h"

#ifdef OPENFRAME_TLS_CHECK_SUPPORTED

#define OPENFRAME_TLS_CHECK_HOST_MAX 256
#define OPENFRAME_TLS_CHECK_MAX_CERTS 10
#define OPENFRAME_TLS_CHECK_CACHE_SIZE 8
#define OPENFRAME_TLS_CHECK_LINE_MAX 512

typedef struct OpenFrameTlsCheck_Job
{
	OpenFrameTlsCheck_LogSink log;	// NULL: the verdict is not logged
	unsigned char key[32];			// SHA-256 of the host and the chain, the cache key
	char host[OPENFRAME_TLS_CHECK_HOST_MAX];
	char leafHex[17];				// first 8 bytes of the leaf SHA-256, to tell certificates apart in the log
	int count;
	unsigned char *der[OPENFRAME_TLS_CHECK_MAX_CERTS];
	int derLen[OPENFRAME_TLS_CHECK_MAX_CERTS];
	unsigned long long started;
	unsigned long long validMs;		// time left until the leaf's notAfter when the job was made
	// Written by the worker before it sets done, read by the chain thread once done is set.
	OpenFrameTlsCheck_Verdict verdict;
	char reason[OPENFRAME_TLS_CHECK_REASON_MAX];
	// 0 running, 1 done (the chain thread owns the job), 2 abandoned (the worker frees it).
#ifdef WIN32
	volatile LONG done;
#else
	int done;
#endif
} OpenFrameTlsCheck_Job;

typedef struct OpenFrameTlsCheck_Entry
{
	int used;
	unsigned char key[32];
	OpenFrameTlsCheck_Verdict verdict;
	char reason[OPENFRAME_TLS_CHECK_REASON_MAX];
	unsigned long long expires;
	unsigned long long validUntil;	// the leaf's notAfter
} OpenFrameTlsCheck_Entry;

// Touched only on the chain thread. The worker touches only its own job until it sets done.
static OpenFrameTlsCheck_Job *g_openframeTlsJob = NULL;
static OpenFrameTlsCheck_Entry g_openframeTlsCache[OPENFRAME_TLS_CHECK_CACHE_SIZE];
static int g_openframeTlsLogged = 0;
static int g_openframeTlsPendingStreak = 0;	// Pendings in a row after a wait; each doubles the next wait, up to 8x

// Both return 1 when the job moved from running to the given state; the full barrier orders the
// worker's writes before done = 1.
#ifdef WIN32
#define OPENFRAME_TLS_JOB_FINISH(job, state) (InterlockedCompareExchange(&(job)->done, (state), 0) == 0)
#define OPENFRAME_TLS_JOB_IS_DONE(job) (InterlockedCompareExchange(&(job)->done, 0, 0) == 1)
#else
#define OPENFRAME_TLS_JOB_FINISH(job, state) __sync_bool_compare_and_swap(&(job)->done, 0, (state))
#define OPENFRAME_TLS_JOB_IS_DONE(job) (__atomic_load_n(&(job)->done, __ATOMIC_ACQUIRE) == 1)
#endif

static unsigned long long OpenFrameTlsCheck_NowMs(void)
{
#ifdef WIN32
	return (unsigned long long)GetTickCount64();
#else
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) { return 0; }
	return ((unsigned long long)ts.tv_sec * 1000ULL) + ((unsigned long long)ts.tv_nsec / 1000000ULL);
#endif
}

static void OpenFrameTlsCheck_SleepBriefly(void)
{
#ifdef WIN32
	Sleep(5);
#else
	struct timespec ts = { 0, 5 * 1000 * 1000 };
	nanosleep(&ts, NULL);
#endif
}

static void OpenFrameTlsCheck_FreeJob(OpenFrameTlsCheck_Job *job)
{
	int i;
	for (i = 0; i < job->count; ++i) { free(job->der[i]); }
	free(job);
}

#ifdef WIN32
// Same parameters as the client's schannel crate (tls_stream.rs, validate): the chain the server
// sent as extra store, server-auth usage, cache-only revocation, SSL policy with the host name,
// unknown revocation ignored.
static OpenFrameTlsCheck_Verdict OpenFrameTlsCheck_VerifyOs(OpenFrameTlsCheck_Job *job, char *reason, size_t reasonLen)
{
	OpenFrameTlsCheck_Verdict verdict = OpenFrameTlsCheck_Error;
	HCERTSTORE store = NULL;
	PCCERT_CONTEXT leaf = NULL;
	PCCERT_CHAIN_CONTEXT chainContext = NULL;
	CERT_CHAIN_PARA chainPara;
	CERT_CHAIN_POLICY_PARA policyPara;
	CERT_CHAIN_POLICY_STATUS policyStatus;
	SSL_EXTRA_CERT_CHAIN_POLICY_PARA sslPara;
	LPSTR usages[] = { szOID_PKIX_KP_SERVER_AUTH, szOID_SERVER_GATED_CRYPTO, szOID_SGC_NETSCAPE };
	WCHAR wideHost[OPENFRAME_TLS_CHECK_HOST_MAX];
	int i;

	store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
	if (store == NULL) { snprintf(reason, reasonLen, "CertOpenStore 0x%08lx", GetLastError()); goto done; }

	if (!CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, job->der[0], (DWORD)job->derLen[0], CERT_STORE_ADD_ALWAYS, &leaf))
	{
		snprintf(reason, reasonLen, "leaf certificate not parsed 0x%08lx", GetLastError());
		goto done;
	}
	for (i = 1; i < job->count; ++i)
	{
		// An intermediate Windows cannot parse is left out, as the TLS stack would leave it out.
		CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, job->der[i], (DWORD)job->derLen[i], CERT_STORE_ADD_ALWAYS, NULL);
	}

	memset(&chainPara, 0, sizeof(chainPara));
	chainPara.cbSize = sizeof(chainPara);
	chainPara.RequestedUsage.dwType = USAGE_MATCH_TYPE_OR;
	chainPara.RequestedUsage.Usage.cUsageIdentifier = (DWORD)(sizeof(usages) / sizeof(usages[0]));
	chainPara.RequestedUsage.Usage.rgpszUsageIdentifier = usages;

	if (!CertGetCertificateChain(NULL, leaf, NULL, store, &chainPara,
		CERT_CHAIN_CACHE_END_CERT | CERT_CHAIN_REVOCATION_CHECK_CACHE_ONLY | CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT,
		NULL, &chainContext))
	{
		snprintf(reason, reasonLen, "CertGetCertificateChain 0x%08lx", GetLastError());
		goto done;
	}

	if (MultiByteToWideChar(CP_UTF8, 0, job->host, -1, wideHost, OPENFRAME_TLS_CHECK_HOST_MAX) == 0)
	{
		snprintf(reason, reasonLen, "host name not converted 0x%08lx", GetLastError());
		goto done;
	}

	memset(&sslPara, 0, sizeof(sslPara));
	sslPara.cbSize = sizeof(sslPara);
	sslPara.dwAuthType = AUTHTYPE_SERVER;
	sslPara.pwszServerName = wideHost;

	memset(&policyPara, 0, sizeof(policyPara));
	policyPara.cbSize = sizeof(policyPara);
	policyPara.dwFlags = CERT_CHAIN_POLICY_IGNORE_ALL_REV_UNKNOWN_FLAGS;
	policyPara.pvExtraPolicyPara = &sslPara;

	memset(&policyStatus, 0, sizeof(policyStatus));
	policyStatus.cbSize = sizeof(policyStatus);

	if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chainContext, &policyPara, &policyStatus))
	{
		snprintf(reason, reasonLen, "CertVerifyCertificateChainPolicy 0x%08lx", GetLastError());
		goto done;
	}

	if (policyStatus.dwError == ERROR_SUCCESS)
	{
		verdict = OpenFrameTlsCheck_Trusted;
	}
	else
	{
		verdict = OpenFrameTlsCheck_NotTrusted;
		snprintf(reason, reasonLen, "0x%08lx", (unsigned long)policyStatus.dwError);
	}

done:
	if (chainContext != NULL) { CertFreeCertificateChain(chainContext); }
	if (leaf != NULL) { CertFreeCertificateContext(leaf); }
	if (store != NULL) { CertCloseStore(store, 0); }
	return verdict;
}
#else
// Same steps as the client's security-framework crate (secure_transport.rs, ClientBuilder
// handshake): the chain the server sent, no extra anchors with the system anchors kept, SSL policy
// for the host, default network fetch, SecTrustEvaluateWithError (SecTrustEvaluate before 10.14).
static OpenFrameTlsCheck_Verdict OpenFrameTlsCheck_VerifyOs(OpenFrameTlsCheck_Job *job, char *reason, size_t reasonLen)
{
	OpenFrameTlsCheck_Verdict verdict = OpenFrameTlsCheck_Error;
	CFMutableArrayRef certs = NULL;
	CFArrayRef noAnchors = NULL;
	CFStringRef host = NULL;
	SecPolicyRef policy = NULL;
	SecTrustRef trust = NULL;
	OSStatus status;
	int i;

	certs = CFArrayCreateMutable(kCFAllocatorDefault, job->count, &kCFTypeArrayCallBacks);
	if (certs == NULL) { snprintf(reason, reasonLen, "out of memory"); goto done; }
	for (i = 0; i < job->count; ++i)
	{
		CFDataRef data = CFDataCreate(kCFAllocatorDefault, job->der[i], job->derLen[i]);
		SecCertificateRef cert = (data != NULL) ? SecCertificateCreateWithData(kCFAllocatorDefault, data) : NULL;
		if (data != NULL) { CFRelease(data); }
		if (cert == NULL)
		{
			if (i == 0) { snprintf(reason, reasonLen, "leaf certificate not parsed"); goto done; }
			continue;
		}
		CFArrayAppendValue(certs, cert);
		CFRelease(cert);
	}

	host = CFStringCreateWithCString(kCFAllocatorDefault, job->host, kCFStringEncodingUTF8);
	if (host == NULL) { snprintf(reason, reasonLen, "host name not converted"); goto done; }
	policy = SecPolicyCreateSSL(true, host);
	if (policy == NULL) { snprintf(reason, reasonLen, "SecPolicyCreateSSL failed"); goto done; }

	status = SecTrustCreateWithCertificates(certs, policy, &trust);
	if (status != errSecSuccess || trust == NULL) { snprintf(reason, reasonLen, "SecTrustCreateWithCertificates %d", (int)status); goto done; }

	noAnchors = CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
	if (noAnchors == NULL) { snprintf(reason, reasonLen, "out of memory"); goto done; }
	status = SecTrustSetAnchorCertificates(trust, noAnchors);
	if (status != errSecSuccess) { snprintf(reason, reasonLen, "SecTrustSetAnchorCertificates %d", (int)status); goto done; }
	status = SecTrustSetAnchorCertificatesOnly(trust, false);
	if (status != errSecSuccess) { snprintf(reason, reasonLen, "SecTrustSetAnchorCertificatesOnly %d", (int)status); goto done; }

	if (__builtin_available(macOS 10.14, *))
	{
		CFErrorRef error = NULL;
		if (SecTrustEvaluateWithError(trust, &error))
		{
			verdict = OpenFrameTlsCheck_Trusted;
		}
		else
		{
			// The code only: the error's description quotes the certificate's names.
			verdict = OpenFrameTlsCheck_NotTrusted;
			snprintf(reason, reasonLen, "%ld", (error != NULL) ? (long)CFErrorGetCode(error) : 0L);
		}
		if (error != NULL) { CFRelease(error); }
	}
	else
	{
		SecTrustResultType result = kSecTrustResultInvalid;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
		status = SecTrustEvaluate(trust, &result);
#pragma clang diagnostic pop
		if (status != errSecSuccess)
		{
			snprintf(reason, reasonLen, "SecTrustEvaluate %d", (int)status);
		}
		else if (result == kSecTrustResultProceed || result == kSecTrustResultUnspecified)
		{
			verdict = OpenFrameTlsCheck_Trusted;
		}
		else
		{
			verdict = OpenFrameTlsCheck_NotTrusted;
			snprintf(reason, reasonLen, "trust result %d", (int)result);
		}
	}

done:
	if (trust != NULL) { CFRelease(trust); }
	if (noAnchors != NULL) { CFRelease(noAnchors); }
	if (policy != NULL) { CFRelease(policy); }
	if (host != NULL) { CFRelease(host); }
	if (certs != NULL) { CFRelease(certs); }
	return verdict;
}
#endif

static void OpenFrameTlsCheck_Run(OpenFrameTlsCheck_Job *job)
{
	char line[OPENFRAME_TLS_CHECK_LINE_MAX];
	OpenFrameTlsCheck_Verdict verdict = OpenFrameTlsCheck_Error;
	unsigned long long started = OpenFrameTlsCheck_NowMs();

	job->reason[0] = 0;
#if defined(WIN32) && defined(_MSC_VER)
	__try
	{
		verdict = OpenFrameTlsCheck_VerifyOs(job, job->reason, sizeof(job->reason));
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		verdict = OpenFrameTlsCheck_Error;
		snprintf(job->reason, sizeof(job->reason), "exception 0x%08lx", (unsigned long)GetExceptionCode());
	}
#else
	verdict = OpenFrameTlsCheck_VerifyOs(job, job->reason, sizeof(job->reason));
#endif
	job->verdict = verdict;

	if (job->log != NULL)
	{
		snprintf(line, sizeof(line), "OpenFrame TLS check: %s (host=%s, leaf=%s, chain=%d%s%s, %llu ms)",
			verdict == OpenFrameTlsCheck_Trusted ? "server certificate trusted by the OS"
			: verdict == OpenFrameTlsCheck_NotTrusted ? "server certificate NOT trusted by the OS"
			: "could not evaluate the server certificate",
			job->host, job->leafHex, job->count, job->reason[0] != 0 ? ", reason=" : "", job->reason,
			OpenFrameTlsCheck_NowMs() - started);
		job->log(line);
	}
	// From here the chain thread owns the job, unless it gave up on it.
	if (!OPENFRAME_TLS_JOB_FINISH(job, 1)) { OpenFrameTlsCheck_FreeJob(job); }
}

#ifdef WIN32
static DWORD WINAPI OpenFrameTlsCheck_Thread(LPVOID arg)
{
	OpenFrameTlsCheck_Run((OpenFrameTlsCheck_Job*)arg);
	return 0;
}
static int OpenFrameTlsCheck_StartWorker(OpenFrameTlsCheck_Job *job)
{
	HANDLE thread = CreateThread(NULL, 0, OpenFrameTlsCheck_Thread, job, 0, NULL);
	if (thread == NULL) { return 0; }
	CloseHandle(thread);
	return 1;
}
#else
static void* OpenFrameTlsCheck_Thread(void *arg)
{
	OpenFrameTlsCheck_Run((OpenFrameTlsCheck_Job*)arg);
	return NULL;
}
static int OpenFrameTlsCheck_StartWorker(OpenFrameTlsCheck_Job *job)
{
	pthread_t thread;
	pthread_attr_t attr;
	int started;
	if (pthread_attr_init(&attr) != 0) { return 0; }
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	started = (pthread_create(&thread, &attr, OpenFrameTlsCheck_Thread, job) == 0);
	pthread_attr_destroy(&attr);
	return started;
}
#endif

// Moves a finished check's verdict into the cache and frees the job.
static void OpenFrameTlsCheck_Collect(unsigned long long now)
{
	OpenFrameTlsCheck_Job *job = g_openframeTlsJob;
	OpenFrameTlsCheck_Entry *slot = NULL;
	int i;

	if (job == NULL || !OPENFRAME_TLS_JOB_IS_DONE(job)) { return; }
	g_openframeTlsJob = NULL;

	// The entry for this key, else a free or expired one, else the one closest to expiry.
	for (i = 0; i < OPENFRAME_TLS_CHECK_CACHE_SIZE && slot == NULL; ++i)
	{
		if (g_openframeTlsCache[i].used && memcmp(g_openframeTlsCache[i].key, job->key, sizeof(job->key)) == 0) { slot = &g_openframeTlsCache[i]; }
	}
	for (i = 0; i < OPENFRAME_TLS_CHECK_CACHE_SIZE && slot == NULL; ++i)
	{
		if (!g_openframeTlsCache[i].used || g_openframeTlsCache[i].expires <= now) { slot = &g_openframeTlsCache[i]; }
	}
	if (slot == NULL)
	{
		slot = &g_openframeTlsCache[0];
		for (i = 1; i < OPENFRAME_TLS_CHECK_CACHE_SIZE; ++i)
		{
			if (g_openframeTlsCache[i].expires < slot->expires) { slot = &g_openframeTlsCache[i]; }
		}
	}

	slot->used = 1;
	memcpy(slot->key, job->key, sizeof(slot->key));
	slot->verdict = job->verdict;
	memcpy(slot->reason, job->reason, sizeof(slot->reason));
	// A trusted verdict never outlives the leaf certificate.
	// At least 1 s, so the connection that waited for it still finds it.
	slot->expires = now + (job->verdict != OpenFrameTlsCheck_Trusted ? OPENFRAME_TLS_CHECK_REFUSED_TTL_MS
		: job->validMs < 1000ULL ? 1000ULL
		: job->validMs < OPENFRAME_TLS_CHECK_TRUSTED_TTL_MS ? job->validMs : OPENFRAME_TLS_CHECK_TRUSTED_TTL_MS);
	slot->validUntil = job->started + job->validMs;
	OpenFrameTlsCheck_FreeJob(job);
}

static int OpenFrameTlsCheck_Lookup(const unsigned char *key, unsigned long long now, OpenFrameTlsCheck_Verdict *verdict, char *reason, size_t reasonLen)
{
	int i;
	for (i = 0; i < OPENFRAME_TLS_CHECK_CACHE_SIZE; ++i)
	{
		OpenFrameTlsCheck_Entry *e = &g_openframeTlsCache[i];
		if (e->used && e->expires > now && memcmp(e->key, key, sizeof(e->key)) == 0)
		{
			*verdict = e->verdict;
			snprintf(reason, reasonLen, "%s", e->reason);
			return 1;
		}
	}
	return 0;
}

// A trusted verdict for this key past its TTL, with the leaf still valid.
static int OpenFrameTlsCheck_LookupStale(const unsigned char *key, unsigned long long now)
{
	int i;
	for (i = 0; i < OPENFRAME_TLS_CHECK_CACHE_SIZE; ++i)
	{
		OpenFrameTlsCheck_Entry *e = &g_openframeTlsCache[i];
		if (e->used && e->verdict == OpenFrameTlsCheck_Trusted && e->validUntil > now && memcmp(e->key, key, sizeof(e->key)) == 0) { return 1; }
	}
	return 0;
}

static int OpenFrameTlsCheck_AddDer(OpenFrameTlsCheck_Job *job, X509 *cert)
{
	unsigned char *out;
	int len = i2d_X509(cert, NULL);
	if (len <= 0 || (job->der[job->count] = (unsigned char*)malloc((size_t)len)) == NULL) { return 0; }
	out = job->der[job->count];
	if (i2d_X509(cert, &out) != len) { free(job->der[job->count]); job->der[job->count] = NULL; return 0; }
	job->derLen[job->count++] = len;
	return 1;
}

// The cache key: the host and every certificate, each length-prefixed.
static int OpenFrameTlsCheck_Key(OpenFrameTlsCheck_Job *job)
{
	EVP_MD_CTX *md = EVP_MD_CTX_new();
	unsigned int keyLen = 0;
	int ok, i;
	if (md == NULL) { return 0; }
	ok = EVP_DigestInit_ex(md, EVP_sha256(), NULL) == 1
		&& EVP_DigestUpdate(md, job->host, strlen(job->host) + 1) == 1;
	for (i = 0; ok && i < job->count; ++i)
	{
		unsigned char len[4] = { (unsigned char)(job->derLen[i] >> 24), (unsigned char)(job->derLen[i] >> 16), (unsigned char)(job->derLen[i] >> 8), (unsigned char)job->derLen[i] };
		ok = EVP_DigestUpdate(md, len, sizeof(len)) == 1 && EVP_DigestUpdate(md, job->der[i], (size_t)job->derLen[i]) == 1;
	}
	ok = ok && EVP_DigestFinal_ex(md, job->key, &keyLen) == 1 && keyLen == sizeof(job->key);
	EVP_MD_CTX_free(md);
	return ok;
}

// Copies the certificates and the host into a new job; NULL on bad input or no memory (reason says which).
static OpenFrameTlsCheck_Job* OpenFrameTlsCheck_NewJob(X509 *leaf, STACK_OF(X509) *others, const char *host, char *reason, size_t reasonLen)
{
	OpenFrameTlsCheck_Job *job;
	unsigned char fingerprint[32];
	unsigned int fingerprintLen = 0;
	size_t hostLen = (host != NULL) ? strlen(host) : 0;
	int i, days = 0, seconds = 0;

	if (leaf == NULL) { snprintf(reason, reasonLen, "no server certificate"); return NULL; }
	if (hostLen == 0 || hostLen >= OPENFRAME_TLS_CHECK_HOST_MAX) { snprintf(reason, reasonLen, "no host name"); return NULL; }
	if (X509_digest(leaf, EVP_sha256(), fingerprint, &fingerprintLen) != 1 || fingerprintLen != sizeof(fingerprint))
	{
		snprintf(reason, reasonLen, "leaf certificate not hashed");
		return NULL;
	}

	if ((job = (OpenFrameTlsCheck_Job*)calloc(1, sizeof(OpenFrameTlsCheck_Job))) == NULL) { snprintf(reason, reasonLen, "out of memory"); return NULL; }
	memcpy(job->host, host, hostLen + 1);
	if (ASN1_TIME_diff(&days, &seconds, NULL, X509_get0_notAfter(leaf)) == 1 && (days > 0 || (days == 0 && seconds > 0)))
	{
		job->validMs = ((unsigned long long)days * 86400ULL + (unsigned long long)seconds) * 1000ULL;
	}
	for (i = 0; i < 8; ++i) { snprintf(job->leafHex + (i * 2), 3, "%02x", fingerprint[i]); }

	if (!OpenFrameTlsCheck_AddDer(job, leaf)) { snprintf(reason, reasonLen, "leaf certificate not encoded"); OpenFrameTlsCheck_FreeJob(job); return NULL; }
	for (i = 0; others != NULL && i < sk_X509_num(others) && job->count < OPENFRAME_TLS_CHECK_MAX_CERTS; ++i)
	{
		X509 *cert = sk_X509_value(others, i);
		// An intermediate that cannot be copied is left out; the OS check then fails or fetches it.
		if (cert != NULL && X509_cmp(cert, leaf) != 0) { OpenFrameTlsCheck_AddDer(job, cert); }
	}
	if (!OpenFrameTlsCheck_Key(job)) { snprintf(reason, reasonLen, "chain not hashed"); OpenFrameTlsCheck_FreeJob(job); return NULL; }
	return job;
}

int OpenFrameTlsCheck_Supported(void)
{
	return 1;
}

int OpenFrameTlsCheck_Running(void)
{
	unsigned long long now = OpenFrameTlsCheck_NowMs();
	OpenFrameTlsCheck_Collect(now);
	return g_openframeTlsJob != NULL && (now - g_openframeTlsJob->started) < OPENFRAME_TLS_CHECK_OVERDUE_MS;
}

OpenFrameTlsCheck_Verdict OpenFrameTlsCheck_Verify(X509 *leaf, STACK_OF(X509) *others, const char *host, char *reason, size_t reasonLen, OpenFrameTlsCheck_LogSink log)
{
	OpenFrameTlsCheck_Verdict verdict = OpenFrameTlsCheck_Error;
	OpenFrameTlsCheck_Job *job;
	unsigned char key[32];
	unsigned long long now, waitStart;

	if (reason == NULL || reasonLen == 0) { return OpenFrameTlsCheck_Error; }
	reason[0] = 0;
	if ((job = OpenFrameTlsCheck_NewJob(leaf, others, host, reason, reasonLen)) == NULL) { return OpenFrameTlsCheck_Error; }
	memcpy(key, job->key, sizeof(key));

	now = OpenFrameTlsCheck_NowMs();
	OpenFrameTlsCheck_Collect(now);
	if (OpenFrameTlsCheck_Lookup(key, now, &verdict, reason, reasonLen)) { OpenFrameTlsCheck_FreeJob(job); g_openframeTlsPendingStreak = 0; return verdict; }

	// A hung check is given up: its worker frees it whenever it returns, and a new check starts.
	if (g_openframeTlsJob != NULL && (now - g_openframeTlsJob->started) >= OPENFRAME_TLS_CHECK_OVERDUE_MS)
	{
		if (OPENFRAME_TLS_JOB_FINISH(g_openframeTlsJob, 2)) { g_openframeTlsJob = NULL; }
		else { OpenFrameTlsCheck_Collect(now); }
		if (OpenFrameTlsCheck_Lookup(key, now, &verdict, reason, reasonLen)) { OpenFrameTlsCheck_FreeJob(job); g_openframeTlsPendingStreak = 0; return verdict; }
	}

	// A trusted verdict past its TTL is still used; the chain is checked again in the background (not logged),
	// and its verdict replaces this one.
	if (OpenFrameTlsCheck_LookupStale(key, now))
	{
		if (g_openframeTlsJob == NULL && OpenFrameTlsCheck_StartWorker(job)) { job->started = now; g_openframeTlsJob = job; }
		else { OpenFrameTlsCheck_FreeJob(job); }
		g_openframeTlsPendingStreak = 0;
		return OpenFrameTlsCheck_Trusted;
	}

	if (g_openframeTlsJob != NULL)
	{
		// One check at a time. Wait only for a check of this very chain.
		int same = memcmp(g_openframeTlsJob->key, key, sizeof(key)) == 0;
		OpenFrameTlsCheck_FreeJob(job);
		if (!same) { return OpenFrameTlsCheck_Pending; }
	}
	else
	{
		job->started = now;
		if (log != NULL && g_openframeTlsLogged < OPENFRAME_TLS_CHECK_MAX_LOGGED)
		{
			job->log = log;
			++g_openframeTlsLogged;
		}
		else if (log != NULL && g_openframeTlsLogged == OPENFRAME_TLS_CHECK_MAX_LOGGED)
		{
			char line[160];
			++g_openframeTlsLogged;
			snprintf(line, sizeof(line), "OpenFrame TLS check: %d verdicts logged, further ones are not logged until the agent restarts", OPENFRAME_TLS_CHECK_MAX_LOGGED);
			log(line);
		}
		if (!OpenFrameTlsCheck_StartWorker(job)) { OpenFrameTlsCheck_FreeJob(job); snprintf(reason, reasonLen, "check not started"); return OpenFrameTlsCheck_Error; }
		g_openframeTlsJob = job;
	}

	// Usually done in tens of milliseconds; a slow one finishes in the background. A server that sends a
	// new leaf on every connection (a TLS inspection proxy) never hits the cache, so after each Pending the
	// next wait doubles, up to 8x, instead of retrying forever.
	waitStart = OpenFrameTlsCheck_NowMs();
	while (!OPENFRAME_TLS_JOB_IS_DONE(g_openframeTlsJob) && (OpenFrameTlsCheck_NowMs() - waitStart) < (OPENFRAME_TLS_CHECK_WAIT_MS << g_openframeTlsPendingStreak)) { OpenFrameTlsCheck_SleepBriefly(); }
	now = OpenFrameTlsCheck_NowMs();
	OpenFrameTlsCheck_Collect(now);
	if (OpenFrameTlsCheck_Lookup(key, now, &verdict, reason, reasonLen)) { g_openframeTlsPendingStreak = 0; return verdict; }
	if (g_openframeTlsPendingStreak < 3) { ++g_openframeTlsPendingStreak; }
	return OpenFrameTlsCheck_Pending;
}

#else

int OpenFrameTlsCheck_Supported(void)
{
	return 0;
}

int OpenFrameTlsCheck_Running(void)
{
	return 0;
}

OpenFrameTlsCheck_Verdict OpenFrameTlsCheck_Verify(X509 *leaf, STACK_OF(X509) *others, const char *host, char *reason, size_t reasonLen, OpenFrameTlsCheck_LogSink log)
{
	(void)leaf; (void)others; (void)host; (void)log;
	if (reason != NULL && reasonLen > 0) { snprintf(reason, reasonLen, "unsupported platform"); }
	return OpenFrameTlsCheck_Error;
}

#endif
#endif
