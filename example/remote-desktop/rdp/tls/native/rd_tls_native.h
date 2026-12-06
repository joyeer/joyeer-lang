#ifndef JOYEER_RDP_TLS_NATIVE_H
#define JOYEER_RDP_TLS_NATIVE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RDP_TLS_OK                    0
#define RDP_TLS_ERR_INVALID_ARGUMENT (-1)
#define RDP_TLS_ERR_INVALID_HANDLE   (-2)
#define RDP_TLS_ERR_IO               (-3)
#define RDP_TLS_ERR_TIMEOUT          (-4)
#define RDP_TLS_ERR_CLOSED           (-5)
#define RDP_TLS_ERR_TLS              (-6)

// Binds an IPv4 TCP listener (SO_REUSEADDR) on bind_ip:port (port 0 = ephemeral).
// Returns positive listener handle (> 0), or negative RDP_TLS_ERR_*.
int64_t joyeer_rdp_listen(const uint8_t* bind_ip, int64_t bind_ip_len, int32_t port);

// Returns the bound local port (> 0) of a listener, or negative error.
int32_t joyeer_rdp_listener_port(int64_t listener_handle);

// Closes a listener handle deterministically.
void joyeer_rdp_close_listener(int64_t listener_handle);

// Accepts one client TCP connection (timeout_ms >= 0; 0 = non-blocking poll).
// Returns positive connection handle (> 0), 0 on timeout, or negative error.
int64_t joyeer_rdp_accept(int64_t listener_handle, int32_t timeout_ms);

// Connects a client TCP socket to host_ip:port (for loopback/automated E2E tests).
int64_t joyeer_rdp_client_connect(const uint8_t* host_ip, int64_t host_ip_len, int32_t port);

// Upgrades an accepted server TCP connection to TLS 1.2/1.3 (STARTTLS for RDP PROTOCOL_SSL).
// If cert_pem_len == 0 or key_pem_len == 0, uses a process-cached self-signed RSA-2048 X.509 cert.
int32_t joyeer_rdp_upgrade_tls_server(
    int64_t conn_handle,
    const uint8_t* cert_pem_path,
    int64_t cert_pem_len,
    const uint8_t* key_pem_path,
    int64_t key_pem_len);

// Upgrades a client TCP connection to TLS 1.2/1.3 (accepting self-signed server certs for tests).
int32_t joyeer_rdp_upgrade_tls_client(int64_t conn_handle);

// Reads up to max_bytes (or exact_len bytes when exact == true) with timeout_ms.
// Returns > 0 (bytes read), 0 on timeout (only when exact == false or 0 bytes read before timeout),
// RDP_TLS_ERR_CLOSED on EOF, or negative error.
int32_t joyeer_rdp_read(
    int64_t conn_handle,
    uint8_t* out_buf,
    int32_t count,
    bool exact,
    int32_t timeout_ms);

// Writes all `len` bytes to the connection (plain TCP before upgrade, TLS after upgrade).
int32_t joyeer_rdp_write_all(
    int64_t conn_handle,
    const uint8_t* buf,
    int64_t len);

// Closes a connection handle (clean TLS shutdown + close(fd)).
void joyeer_rdp_close_conn(int64_t conn_handle);

#ifdef __cplusplus
}
#endif

#endif // JOYEER_RDP_TLS_NATIVE_H
