#if defined(__APPLE__)

#include "rd_tls_native.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <os/lock.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <openssl/bn.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#define RDP_MAX_LISTENERS 16u
#define RDP_MAX_CONNS 64u

typedef struct RdpListener {
    atomic_uint ref_count;
    int fd;
    int32_t port;
} RdpListener;

typedef struct RdpConn {
    atomic_uint ref_count;
    int fd;
    SSL_CTX* owned_ctx;
    SSL* ssl;
    bool tls_active;
} RdpConn;

typedef struct ListenerSlot {
    uint32_t gen;
    bool occupied;
    RdpListener* ptr;
} ListenerSlot;

typedef struct ConnSlot {
    uint32_t gen;
    bool occupied;
    RdpConn* ptr;
} ConnSlot;

static os_unfair_lock g_tls_lock = OS_UNFAIR_LOCK_INIT;
static ListenerSlot g_listeners[RDP_MAX_LISTENERS];
static ConnSlot g_conns[RDP_MAX_CONNS];
static SSL_CTX* g_default_server_ctx = NULL;
static SSL_CTX* g_default_client_ctx = NULL;

static int64_t encode_handle(uint32_t slot, uint32_t gen) {
    return ((int64_t)gen << 16) | (int64_t)(slot + 1u);
}

static bool decode_handle(int64_t handle, uint32_t max_slots, uint32_t* out_slot, uint32_t* out_gen) {
    if (handle <= 0) return false;
    uint32_t s = (uint32_t)(handle & 0xFFFF);
    uint32_t g = (uint32_t)(((uint64_t)handle >> 16) & 0xFFFFFFFFu);
    if (s == 0 || s > max_slots || g == 0) return false;
    *out_slot = s - 1u;
    *out_gen = g;
    return true;
}

static void release_listener(RdpListener* l) {
    if (l == NULL) return;
    if (atomic_fetch_sub_explicit(&l->ref_count, 1u, memory_order_acq_rel) == 1u) {
        if (l->fd >= 0) close(l->fd);
        free(l);
    }
}

static RdpListener* acquire_listener(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!decode_handle(handle, RDP_MAX_LISTENERS, &slot, &gen)) return NULL;
    os_unfair_lock_lock(&g_tls_lock);
    RdpListener* l = NULL;
    if (g_listeners[slot].occupied && g_listeners[slot].gen == gen) {
        l = g_listeners[slot].ptr;
        if (l != NULL) atomic_fetch_add_explicit(&l->ref_count, 1u, memory_order_relaxed);
    }
    os_unfair_lock_unlock(&g_tls_lock);
    return l;
}

static void release_conn(RdpConn* c) {
    if (c == NULL) return;
    if (atomic_fetch_sub_explicit(&c->ref_count, 1u, memory_order_acq_rel) == 1u) {
        if (c->ssl != NULL) {
            SSL_shutdown(c->ssl);
            SSL_free(c->ssl);
        }
        if (c->owned_ctx != NULL) SSL_CTX_free(c->owned_ctx);
        if (c->fd >= 0) close(c->fd);
        free(c);
    }
}

static RdpConn* acquire_conn(int64_t handle) {
    uint32_t slot = 0, gen = 0;
    if (!decode_handle(handle, RDP_MAX_CONNS, &slot, &gen)) return NULL;
    os_unfair_lock_lock(&g_tls_lock);
    RdpConn* c = NULL;
    if (g_conns[slot].occupied && g_conns[slot].gen == gen) {
        c = g_conns[slot].ptr;
        if (c != NULL) atomic_fetch_add_explicit(&c->ref_count, 1u, memory_order_relaxed);
    }
    os_unfair_lock_unlock(&g_tls_lock);
    return c;
}

static uint64_t mono_ms(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000ULL;
}

static void configure_tcp_fd(int fd) {
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    int buf = 1024 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buf, sizeof(buf));
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf, sizeof(buf));
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

static int poll_fd_until(int fd, short events, uint64_t deadline_ms) {
    uint64_t now = mono_ms();
    int wait_ms = (now < deadline_ms) ? (int)(deadline_ms - now) : 0;
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, wait_ms);
    if (pr < 0 && errno == EINTR) return 1;
    return pr;
}

static bool run_ssl_handshake_with_timeout(SSL* ssl, int fd, bool is_server, int32_t timeout_ms) {
    uint64_t deadline = mono_ms() + (uint64_t)timeout_ms;
    while (true) {
        int rc = is_server ? SSL_accept(ssl) : SSL_connect(ssl);
        if (rc == 1) return true;
        int err = SSL_get_error(ssl, rc);
        short ev = 0;
        if (err == SSL_ERROR_WANT_READ) ev = POLLIN;
        else if (err == SSL_ERROR_WANT_WRITE) ev = POLLOUT;
        else return false;
        int pr = poll_fd_until(fd, ev, deadline);
        if (pr <= 0) return false;
    }
}

static SSL_CTX* get_or_create_default_server_ctx(void) {
    os_unfair_lock_lock(&g_tls_lock);
    SSL_CTX* existing = g_default_server_ctx;
    if (existing != NULL) {
        SSL_CTX_up_ref(existing);
        os_unfair_lock_unlock(&g_tls_lock);
        return existing;
    }
    os_unfair_lock_unlock(&g_tls_lock);

    SSL_CTX* ctx = SSL_CTX_new(TLS_server_method());
    if (ctx == NULL) return NULL;
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);

    EVP_PKEY* pkey = EVP_RSA_gen(2048);
    if (pkey == NULL) {
        SSL_CTX_free(ctx);
        return NULL;
    }

    X509* x509 = X509_new();
    if (x509 == NULL) {
        EVP_PKEY_free(pkey);
        SSL_CTX_free(ctx);
        return NULL;
    }
    X509_set_version(x509, 2); // X.509 v3
    ASN1_INTEGER_set(X509_get_serialNumber(x509), (long)time(NULL));
    X509_gmtime_adj(X509_getm_notBefore(x509), -86400L);
    X509_gmtime_adj(X509_getm_notAfter(x509), 365L * 86400L);
    X509_set_pubkey(x509, pkey);

    char hostname[128] = "joyeer-macos-rdp";
    if (gethostname(hostname, sizeof(hostname) - 1) == 0) {
        hostname[sizeof(hostname) - 1] = '\0';
        if (hostname[0] == '\0') strcpy(hostname, "joyeer-macos-rdp");
    }

    X509_NAME* name = X509_get_subject_name(x509);
    X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, (const unsigned char*)"Joyeer Remote Desktop", -1, -1, 0);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char*)hostname, -1, -1, 0);
    X509_set_issuer_name(x509, name);

    // Add X.509 v3 extensions expected by Windows Schannel / mstsc.exe.
    X509V3_CTX v3ctx;
    X509V3_set_ctx_nodb(&v3ctx);
    X509V3_set_ctx(&v3ctx, x509, x509, NULL, NULL, 0);
    const char* ext_specs[3][2] = {
        {"basicConstraints", "CA:FALSE"},
        {"keyUsage", "digitalSignature,keyEncipherment"},
        {"extendedKeyUsage", "serverAuth"},
    };
    for (int i = 0; i < 3; ++i) {
        X509_EXTENSION* ext = X509V3_EXT_conf_nid(NULL, &v3ctx, OBJ_txt2nid(ext_specs[i][0]), ext_specs[i][1]);
        if (ext != NULL) {
            X509_add_ext(x509, ext, -1);
            X509_EXTENSION_free(ext);
        }
    }

    if (X509_sign(x509, pkey, EVP_sha256()) == 0 ||
        SSL_CTX_use_certificate(ctx, x509) != 1 ||
        SSL_CTX_use_PrivateKey(ctx, pkey) != 1 ||
        SSL_CTX_check_private_key(ctx) != 1) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        SSL_CTX_free(ctx);
        return NULL;
    }
    X509_free(x509);
    EVP_PKEY_free(pkey);

    os_unfair_lock_lock(&g_tls_lock);
    if (g_default_server_ctx == NULL) {
        g_default_server_ctx = ctx;
        SSL_CTX_up_ref(g_default_server_ctx);
        os_unfair_lock_unlock(&g_tls_lock);
        return ctx;
    }
    SSL_CTX* winner = g_default_server_ctx;
    SSL_CTX_up_ref(winner);
    os_unfair_lock_unlock(&g_tls_lock);
    SSL_CTX_free(ctx);
    return winner;
}

static SSL_CTX* get_or_create_default_client_ctx(void) {
    os_unfair_lock_lock(&g_tls_lock);
    if (g_default_client_ctx != NULL) {
        SSL_CTX* existing = g_default_client_ctx;
        SSL_CTX_up_ref(existing);
        os_unfair_lock_unlock(&g_tls_lock);
        return existing;
    }
    os_unfair_lock_unlock(&g_tls_lock);

    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (ctx == NULL) return NULL;
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);

    os_unfair_lock_lock(&g_tls_lock);
    if (g_default_client_ctx == NULL) {
        g_default_client_ctx = ctx;
        SSL_CTX_up_ref(g_default_client_ctx);
        os_unfair_lock_unlock(&g_tls_lock);
        return ctx;
    }
    SSL_CTX* winner = g_default_client_ctx;
    SSL_CTX_up_ref(winner);
    os_unfair_lock_unlock(&g_tls_lock);
    SSL_CTX_free(ctx);
    return winner;
}

static int64_t register_conn(int fd) {
    configure_tcp_fd(fd);
    RdpConn* c = (RdpConn*)calloc(1, sizeof(RdpConn));
    if (c == NULL) {
        close(fd);
        return RDP_TLS_ERR_IO;
    }
    atomic_init(&c->ref_count, 1u);
    c->fd = fd;

    os_unfair_lock_lock(&g_tls_lock);
    int64_t handle = RDP_TLS_ERR_IO;
    for (uint32_t i = 0; i < RDP_MAX_CONNS; ++i) {
        if (!g_conns[i].occupied) {
            g_conns[i].gen += 1u;
            if (g_conns[i].gen == 0u) g_conns[i].gen = 1u;
            g_conns[i].occupied = true;
            g_conns[i].ptr = c;
            handle = encode_handle(i, g_conns[i].gen);
            break;
        }
    }
    os_unfair_lock_unlock(&g_tls_lock);
    if (handle <= 0) release_conn(c);
    return handle;
}

int64_t joyeer_rdp_listen(const uint8_t* bind_ip, int64_t bind_ip_len, int32_t port) {
    if (port < 0 || port > 65535 || bind_ip == NULL || bind_ip_len <= 0 || bind_ip_len >= 64) {
        return RDP_TLS_ERR_INVALID_ARGUMENT;
    }
    char ip_str[64];
    memcpy(ip_str, bind_ip, (size_t)bind_ip_len);
    ip_str[bind_ip_len] = '\0';

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip_str, &addr.sin_addr) != 1) {
        return RDP_TLS_ERR_INVALID_ARGUMENT;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return RDP_TLS_ERR_IO;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));

    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return RDP_TLS_ERR_IO;
    }

    struct sockaddr_in bound;
    socklen_t bound_len = sizeof(bound);
    int32_t bound_port = port;
    if (getsockname(fd, (struct sockaddr*)&bound, &bound_len) == 0) {
        bound_port = (int32_t)ntohs(bound.sin_port);
    }

    RdpListener* l = (RdpListener*)calloc(1, sizeof(RdpListener));
    if (l == NULL) {
        close(fd);
        return RDP_TLS_ERR_IO;
    }
    atomic_init(&l->ref_count, 1u);
    l->fd = fd;
    l->port = bound_port;

    os_unfair_lock_lock(&g_tls_lock);
    int64_t handle = RDP_TLS_ERR_IO;
    for (uint32_t i = 0; i < RDP_MAX_LISTENERS; ++i) {
        if (!g_listeners[i].occupied) {
            g_listeners[i].gen += 1u;
            if (g_listeners[i].gen == 0u) g_listeners[i].gen = 1u;
            g_listeners[i].occupied = true;
            g_listeners[i].ptr = l;
            handle = encode_handle(i, g_listeners[i].gen);
            break;
        }
    }
    os_unfair_lock_unlock(&g_tls_lock);
    if (handle <= 0) release_listener(l);
    return handle;
}

int32_t joyeer_rdp_listener_port(int64_t listener_handle) {
    RdpListener* l = acquire_listener(listener_handle);
    if (l == NULL) return RDP_TLS_ERR_INVALID_HANDLE;
    int32_t port = l->port;
    release_listener(l);
    return port;
}

void joyeer_rdp_close_listener(int64_t listener_handle) {
    uint32_t slot = 0, gen = 0;
    if (!decode_handle(listener_handle, RDP_MAX_LISTENERS, &slot, &gen)) return;
    os_unfair_lock_lock(&g_tls_lock);
    RdpListener* l = NULL;
    if (g_listeners[slot].occupied && g_listeners[slot].gen == gen) {
        l = g_listeners[slot].ptr;
        g_listeners[slot].occupied = false;
        g_listeners[slot].ptr = NULL;
    }
    os_unfair_lock_unlock(&g_tls_lock);
    release_listener(l);
}

int64_t joyeer_rdp_accept(int64_t listener_handle, int32_t timeout_ms) {
    if (timeout_ms < 0) return RDP_TLS_ERR_INVALID_ARGUMENT;
    RdpListener* l = acquire_listener(listener_handle);
    if (l == NULL) return RDP_TLS_ERR_INVALID_HANDLE;

    struct pollfd pfd;
    pfd.fd = l->fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr == 0) {
        release_listener(l);
        return 0;
    }
    if (pr < 0) {
        release_listener(l);
        return (errno == EINTR) ? 0 : RDP_TLS_ERR_IO;
    }

    int cfd = accept(l->fd, NULL, NULL);
    release_listener(l);
    if (cfd < 0) return RDP_TLS_ERR_IO;
    return register_conn(cfd);
}

int64_t joyeer_rdp_client_connect(const uint8_t* host_ip, int64_t host_ip_len, int32_t port) {
    if (port <= 0 || port > 65535 || host_ip == NULL || host_ip_len <= 0 || host_ip_len >= 64) {
        return RDP_TLS_ERR_INVALID_ARGUMENT;
    }
    char ip_str[64];
    memcpy(ip_str, host_ip, (size_t)host_ip_len);
    ip_str[host_ip_len] = '\0';

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip_str, &addr.sin_addr) != 1) {
        return RDP_TLS_ERR_INVALID_ARGUMENT;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return RDP_TLS_ERR_IO;
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return RDP_TLS_ERR_IO;
    }
    return register_conn(fd);
}

int32_t joyeer_rdp_upgrade_tls_server(
    int64_t conn_handle,
    const uint8_t* cert_pem_path,
    int64_t cert_pem_len,
    const uint8_t* key_pem_path,
    int64_t key_pem_len) {
    RdpConn* c = acquire_conn(conn_handle);
    if (c == NULL) return RDP_TLS_ERR_INVALID_HANDLE;
    if (c->tls_active) {
        release_conn(c);
        return RDP_TLS_OK;
    }

    SSL_CTX* ctx = NULL;
    if (cert_pem_path != NULL && cert_pem_len > 0 && key_pem_path != NULL && key_pem_len > 0 &&
        cert_pem_len < 1024 && key_pem_len < 1024) {
        char cert_p[1024];
        char key_p[1024];
        memcpy(cert_p, cert_pem_path, (size_t)cert_pem_len);
        cert_p[cert_pem_len] = '\0';
        memcpy(key_p, key_pem_path, (size_t)key_pem_len);
        key_p[key_pem_len] = '\0';
        ctx = SSL_CTX_new(TLS_server_method());
        if (ctx != NULL) {
            SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
            if (SSL_CTX_use_certificate_chain_file(ctx, cert_p) != 1 ||
                SSL_CTX_use_PrivateKey_file(ctx, key_p, SSL_FILETYPE_PEM) != 1 ||
                SSL_CTX_check_private_key(ctx) != 1) {
                SSL_CTX_free(ctx);
                ctx = NULL;
            }
        }
    } else {
        ctx = get_or_create_default_server_ctx();
    }
    if (ctx == NULL) {
        release_conn(c);
        return RDP_TLS_ERR_TLS;
    }

    SSL* ssl = SSL_new(ctx);
    if (ssl == NULL) {
        SSL_CTX_free(ctx);
        release_conn(c);
        return RDP_TLS_ERR_TLS;
    }
    SSL_clear_mode(ssl, SSL_MODE_AUTO_RETRY);
    SSL_set_fd(ssl, c->fd);

    if (!run_ssl_handshake_with_timeout(ssl, c->fd, true, 10000)) {
        fprintf(stderr, "[rdp-tls] SSL_accept failed:\n");
        ERR_print_errors_fp(stderr);
        fflush(stderr);
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        release_conn(c);
        return RDP_TLS_ERR_TLS;
    }

    c->owned_ctx = ctx;
    c->ssl = ssl;
    c->tls_active = true;
    release_conn(c);
    return RDP_TLS_OK;
}

int32_t joyeer_rdp_upgrade_tls_client(int64_t conn_handle) {
    RdpConn* c = acquire_conn(conn_handle);
    if (c == NULL) return RDP_TLS_ERR_INVALID_HANDLE;
    if (c->tls_active) {
        release_conn(c);
        return RDP_TLS_OK;
    }

    SSL_CTX* ctx = get_or_create_default_client_ctx();
    if (ctx == NULL) {
        release_conn(c);
        return RDP_TLS_ERR_TLS;
    }
    SSL* ssl = SSL_new(ctx);
    if (ssl == NULL) {
        SSL_CTX_free(ctx);
        release_conn(c);
        return RDP_TLS_ERR_TLS;
    }
    SSL_clear_mode(ssl, SSL_MODE_AUTO_RETRY);
    SSL_set_fd(ssl, c->fd);

    if (!run_ssl_handshake_with_timeout(ssl, c->fd, false, 10000)) {
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        release_conn(c);
        return RDP_TLS_ERR_TLS;
    }

    c->owned_ctx = ctx;
    c->ssl = ssl;
    c->tls_active = true;
    release_conn(c);
    return RDP_TLS_OK;
}

int32_t joyeer_rdp_read(
    int64_t conn_handle,
    uint8_t* out_buf,
    int32_t count,
    bool exact,
    int32_t timeout_ms) {
    if (out_buf == NULL || count <= 0 || timeout_ms < 0) return RDP_TLS_ERR_INVALID_ARGUMENT;
    RdpConn* c = acquire_conn(conn_handle);
    if (c == NULL) return RDP_TLS_ERR_INVALID_HANDLE;

    uint64_t deadline = mono_ms() + (uint64_t)timeout_ms;
    int32_t total = 0;

    while (total < count) {
        if (c->tls_active) {
            // Check OpenSSL's full internal buffer (including unprocessed encrypted records).
            if (!SSL_has_pending(c->ssl)) {
                int pr = poll_fd_until(c->fd, POLLIN, deadline);
                if (pr == 0) {
                    release_conn(c);
                    if (total > 0 && !exact) return total;
                    return (total == 0) ? 0 : RDP_TLS_ERR_TIMEOUT;
                }
                if (pr < 0) {
                    release_conn(c);
                    return RDP_TLS_ERR_IO;
                }
            }

            int r = SSL_read(c->ssl, out_buf + total, count - total);
            if (r > 0) {
                total += (int32_t)r;
                if (!exact) break;
                continue;
            }
            int err = SSL_get_error(c->ssl, r);
            if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
                short ev = (err == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT;
                int pr = poll_fd_until(c->fd, ev, deadline);
                if (pr == 0) {
                    release_conn(c);
                    if (total > 0 && !exact) return total;
                    return (total == 0) ? 0 : RDP_TLS_ERR_TIMEOUT;
                }
                if (pr < 0) {
                    release_conn(c);
                    return RDP_TLS_ERR_IO;
                }
                continue;
            }
            release_conn(c);
            return (err == SSL_ERROR_ZERO_RETURN || r == 0) ? RDP_TLS_ERR_CLOSED : RDP_TLS_ERR_IO;
        } else {
            ssize_t r = recv(c->fd, out_buf + total, (size_t)(count - total), 0);
            if (r > 0) {
                total += (int32_t)r;
                if (!exact) break;
                continue;
            }
            if (r == 0) {
                release_conn(c);
                return RDP_TLS_ERR_CLOSED;
            }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                int pr = poll_fd_until(c->fd, POLLIN, deadline);
                if (pr == 0) {
                    release_conn(c);
                    if (total > 0 && !exact) return total;
                    return (total == 0) ? 0 : RDP_TLS_ERR_TIMEOUT;
                }
                if (pr < 0) {
                    release_conn(c);
                    return RDP_TLS_ERR_IO;
                }
                continue;
            }
            release_conn(c);
            return RDP_TLS_ERR_IO;
        }
    }

    release_conn(c);
    return total;
}

int32_t joyeer_rdp_write_all(
    int64_t conn_handle,
    const uint8_t* buf,
    int64_t len) {
    if (len < 0 || (len > 0 && buf == NULL)) return RDP_TLS_ERR_INVALID_ARGUMENT;
    if (len == 0) return RDP_TLS_OK;
    RdpConn* c = acquire_conn(conn_handle);
    if (c == NULL) return RDP_TLS_ERR_INVALID_HANDLE;

    uint64_t deadline = mono_ms() + 10000ULL;
    int64_t sent = 0;
    while (sent < len) {
        int chunk = (len - sent > 65536) ? 65536 : (int)(len - sent);
        if (c->tls_active) {
            int w = SSL_write(c->ssl, buf + sent, chunk);
            if (w > 0) {
                sent += w;
                continue;
            }
            int err = SSL_get_error(c->ssl, w);
            if (err == SSL_ERROR_WANT_WRITE || err == SSL_ERROR_WANT_READ) {
                short ev = (err == SSL_ERROR_WANT_WRITE) ? POLLOUT : POLLIN;
                int pr = poll_fd_until(c->fd, ev, deadline);
                if (pr <= 0) {
                    release_conn(c);
                    return (pr == 0) ? RDP_TLS_ERR_TIMEOUT : RDP_TLS_ERR_IO;
                }
                continue;
            }
            release_conn(c);
            return RDP_TLS_ERR_IO;
        } else {
            ssize_t w = send(c->fd, buf + sent, (size_t)chunk, 0);
            if (w > 0) {
                sent += w;
                continue;
            }
            if (w < 0 && errno == EINTR) continue;
            if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                int pr = poll_fd_until(c->fd, POLLOUT, deadline);
                if (pr <= 0) {
                    release_conn(c);
                    return (pr == 0) ? RDP_TLS_ERR_TIMEOUT : RDP_TLS_ERR_IO;
                }
                continue;
            }
            release_conn(c);
            return RDP_TLS_ERR_IO;
        }
    }

    release_conn(c);
    return RDP_TLS_OK;
}

void joyeer_rdp_close_conn(int64_t conn_handle) {
    uint32_t slot = 0, gen = 0;
    if (!decode_handle(conn_handle, RDP_MAX_CONNS, &slot, &gen)) return;
    os_unfair_lock_lock(&g_tls_lock);
    RdpConn* c = NULL;
    if (g_conns[slot].occupied && g_conns[slot].gen == gen) {
        c = g_conns[slot].ptr;
        g_conns[slot].occupied = false;
        g_conns[slot].ptr = NULL;
    }
    os_unfair_lock_unlock(&g_tls_lock);
    release_conn(c);
}

#endif // defined(__APPLE__)
