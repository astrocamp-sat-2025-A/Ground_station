#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include "cJSON.h"

#ifdef _WIN32
    #include <direct.h>
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <stdint.h> 
    #include <windows.h>
    #pragma comment(lib, "ws2_32.lib")
#else
    #include <unistd.h>
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #define INVALID_SOCKET -1
    #define SOCKET_ERROR   -1
    typedef int SOCKET;
#endif

// =================================================================
// --- 設定 (Settings) ---
// =================================================================
#define HTTP_PORT    8080
#define DATA_PORT    12345
#define COMMAND_PORT 12346
#define BUFFER_SIZE  4096

// =================================================================
// --- グローバル変数 (Global Variables) ---
// =================================================================
SOCKET g_pico_command_socket = INVALID_SOCKET;
volatile int g_senser_values[4] = {0, 0, 0, 0};
volatile float g_current_angle = 0.0f;
pthread_mutex_t g_socket_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_count_mutex = PTHREAD_MUTEX_INITIALIZER;

// =================================================================
// --- プロトタイプ宣言 (Function Prototypes) ---
// =================================================================
void send_http_response(SOCKET sock, const char* status, const char* content_type, const char* body, size_t body_len);
void handle_api_upload_image_data(SOCKET client_sock, const char* request_body);
void handle_api_create_image(SOCKET client_sock);

// =================================================================
// --- ユーティリティ関数 (Utility Functions) ---
// =================================================================
int hex_char_to_int(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
}

size_t hex_string_to_bytes(const char* hex_str, unsigned char* dest, size_t dest_len) {
    size_t hex_len = strlen(hex_str);
    if (hex_len % 2 != 0) return 0;

    size_t output_bytes = hex_len / 2;
    if (output_bytes > dest_len) return 0;

    for (size_t i = 0; i < output_bytes; ++i) {
        int high = hex_char_to_int(hex_str[i * 2]);
        int low = hex_char_to_int(hex_str[i * 2 + 1]);
        if (high == -1 || low == -1) return 0;
        dest[i] = (high << 4) | low;
    }
    return output_bytes;
}

void die_with_error(const char *msg) {
    #ifdef _WIN32
        fprintf(stderr, "%s: %d\n", msg, WSAGetLastError());
    #else
        perror(msg);
    #endif
    exit(EXIT_FAILURE);
}

void close_socket(SOCKET sock) {
    #ifdef _WIN32
        closesocket(sock);
    #else
        close(sock);
    #endif
}

SOCKET create_listening_socket(uint16_t port, int backlog) {
    SOCKET sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == INVALID_SOCKET) {
        die_with_error("socket() failed");
    }

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    server_addr.sin_port = htons(port);

    if (bind(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) == SOCKET_ERROR) {
        close_socket(sock);
        die_with_error("bind() failed");
    }

    if (listen(sock, backlog) == SOCKET_ERROR) {
        close_socket(sock);
        die_with_error("listen() failed");
    }
    
    printf("[*] Server listening on port %u\n", port);
    return sock;
}

// =================================================================
// --- HTTPサーバー用ヘルパー関数 (HTTP Server Helpers) ---
// =================================================================
const char* get_content_type(const char* path) {
    if (strstr(path, ".html")) return "text/html";
    if (strstr(path, ".css"))  return "text/css";
    if (strstr(path, ".js"))   return "application/javascript";
    if (strstr(path, ".jpg"))  return "image/jpeg";
    if (strstr(path, ".png"))  return "image/png";
    return "text/plain";
}

void send_http_response(SOCKET sock, const char* status, const char* content_type, const char* body, size_t body_len) {
    char header[BUFFER_SIZE];
    sprintf(header, "%s\r\n"
                    "Content-Type: %s\r\n"
                    "Content-Length: %zu\r\n"
                    "Connection: close\r\n"
                    "Cache-Control: no-cache, no-store, must-revalidate\r\n"
                    "Pragma: no-cache\r\n"
                    "Expires: 0\r\n\r\n",
                    status, content_type, body_len);
    send(sock, header, strlen(header), 0);
    if (body && body_len > 0) {
        send(sock, body, body_len, 0);
    }
}

void handle_static_file(SOCKET client_sock, const char* path) {
    char filepath[260];
    if (strcmp(path, "/") == 0) {
        strcpy(filepath, "index.html");
    } else {
        if (strstr(path, "..")) {
            send_http_response(client_sock, "HTTP/1.1 400 Bad Request", "text/plain", "Bad Request", 11);
            return;
        }
        strcpy(filepath, path + 1);
    }

    char* query_string = strchr(filepath, '?');
    if (query_string) {
        *query_string = '\0'; // '?' をヌル文字に置き換えて、それ以降を無視する
    }

    printf("[DEBUG] Attempting to open file at path: '%s'\n", filepath);

    FILE *fp = fopen(filepath, "rb");
    if (fp == NULL) {
        send_http_response(client_sock, "HTTP/1.1 404 Not Found", "text/plain", "Not Found", 9);
        return;
    }

    fseek(fp, 0, SEEK_END);
    long filesize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    char *file_content = (char*)malloc(filesize);
    if (file_content) {
        fread(file_content, 1, filesize, fp);
        const char* content_type = get_content_type(filepath);
        send_http_response(client_sock, "HTTP/1.1 200 OK", content_type, file_content, filesize);
        free(file_content);
    } else {
        // ★ 変更点: malloc失敗時のエラー応答
        send_http_response(client_sock, "HTTP/1.1 500 Internal Server Error", "text/plain", "Memory allocation failed", 24);
    }
    fclose(fp);
}

// --- APIハンドラ ---
void handle_api_get_senser_data(SOCKET client_sock) {
    int local_values[4];
    float local_angle;

    pthread_mutex_lock(&g_count_mutex);
    memcpy(local_values, (void*)g_senser_values, sizeof(g_senser_values));
    local_angle = g_current_angle;
    pthread_mutex_unlock(&g_count_mutex);
    
    char json_body[256];
    sprintf(json_body, "{\"senser1\":%d, \"senser2\":%d, \"senser3\":%d, \"senser4\":%d, \"angle\":%.2f}",
            local_values[0], local_values[1], local_values[2], local_values[3], local_angle);
            
    send_http_response(client_sock, "HTTP/1.1 200 OK", "application/json", json_body, strlen(json_body));
}

void handle_api_start_command(SOCKET client_sock) {
    pthread_mutex_lock(&g_socket_mutex);
    const char* message;
    if (g_pico_command_socket != INVALID_SOCKET) {
        send(g_pico_command_socket, "START", 5, 0);
        printf("[HTTP] Sent 'START' command to PicoW.\n");
        message = "{\"message\":\"Command sent to PicoW.\"}";
    } else {
        message = "{\"message\":\"PicoW is not connected.\"}";
    }
    pthread_mutex_unlock(&g_socket_mutex);
    send_http_response(client_sock, "HTTP/1.1 200 OK", "application/json", message, strlen(message));
}

void handle_api_capture_command(SOCKET client_sock) {
    pthread_mutex_lock(&g_socket_mutex);
    const char* message;
    if (g_pico_command_socket != INVALID_SOCKET) {
        // PicoWに "CAPTURE" という7バイトの文字列を送信
        send(g_pico_command_socket, "CAPTURE", 7, 0);
        printf("[HTTP] Sent 'CAPTURE' command to PicoW.\n");
        message = "{\"message\":\"Capture command sent to PicoW.\"}";
    } else {
        message = "{\"message\":\"PicoW is not connected.\"}";
    }
    pthread_mutex_unlock(&g_socket_mutex);
    send_http_response(client_sock, "HTTP/1.1 200 OK", "application/json", message, strlen(message));
}

void handle_api_create_image(SOCKET client_sock) {
    printf("[HTTP] Received request to create image.\n");
    int result = system("\"C:\\Users\\kobas\\AppData\\Local\\Programs\\Python\\Python313\\python.exe\" image_server.py bin_files/image_data.bin");

    if (result != 0) {
        const char* msg = "{\"error\":\"Failed to execute conversion program.\"}";
        send_http_response(client_sock, "HTTP/1.1 500 Internal Server Error", "application/json", msg, strlen(msg));
        printf("[HTTP] Failed to execute conversion program.\n");
        return;
    }

    const char* image_path = "/images/output.png";
    char json_body[256];
    sprintf(json_body, "{\"imageUrl\":\"%s?t=%ld\"}", image_path, time(NULL));
    send_http_response(client_sock, "HTTP/1.1 200 OK", "application/json", json_body, strlen(json_body));
    printf("[HTTP] Image created. Sent back URL: %s\n", image_path);
}

void handle_api_upload_image_data(SOCKET client_sock, const char* request_body) {
    cJSON *root = cJSON_Parse(request_body);
    if (!root) {
        send_http_response(client_sock, "HTTP/1.1 400 Bad Request", "text/plain", "Invalid JSON", 12);
        return;
    }

    cJSON *hex_data_item = cJSON_GetObjectItem(root, "hexData");
    if (!cJSON_IsString(hex_data_item) || !hex_data_item->valuestring) {
        send_http_response(client_sock, "HTTP/1.1 400 Bad Request", "text/plain", "hexData not found", 17);
        cJSON_Delete(root);
        return;
    }
    
    size_t binary_buffer_size = strlen(hex_data_item->valuestring) / 2;
    unsigned char* binary_data = (unsigned char*)malloc(binary_buffer_size);
    if (!binary_data) {
        send_http_response(client_sock, "HTTP/1.1 500 Internal Server Error", "text/plain", "Memory allocation failed", 24);
        cJSON_Delete(root);
        return;
    }

    size_t converted_bytes = hex_string_to_bytes(hex_data_item->valuestring, binary_data, binary_buffer_size);
    cJSON_Delete(root);

    if (converted_bytes == 0) {
        send_http_response(client_sock, "HTTP/1.1 400 Bad Request", "text/plain", "Hex conversion failed", 21);
        free(binary_data);
        return;
    }
    
    FILE *fp = fopen("bin_files/received_data.bin", "wb");
    if (!fp) {
        send_http_response(client_sock, "HTTP/1.1 500 Internal Server Error", "text/plain", "Failed to open file for writing", 30);
        free(binary_data);
        return;
    }
    fwrite(binary_data, 1, converted_bytes, fp);
    fclose(fp);
    free(binary_data);

    int result = system("\"C:\\Users\\kobas\\AppData\\Local\\Programs\\Python\\Python313\\python.exe\" image_server.py bin_files/image_data.bin");
    if (result != 0) { /* ... エラー処理 ... */ return; }

    const char* image_path = "/images/output.png";
    char json_body[256];
    sprintf(json_body, "{\"imageUrl\":\"%s?t=%ld\"}", image_path, time(NULL));
    send_http_response(client_sock, "HTTP/1.1 200 OK", "application/json", json_body, strlen(json_body));
    printf("[HTTP] Image data received and processed successfully.\n");
}

void http_request_router(SOCKET client_sock, const char* method, const char* path, const char* body) {
    if (strcmp(method, "GET") == 0) {
        if (strcmp(path, "/start-command") == 0) {
            handle_api_start_command(client_sock);
        } 
        else if (strcmp(path, "/capture-command") == 0) {
            handle_api_capture_command(client_sock);
        } 
        else if (strcmp(path, "/get-senser-data") == 0) {
            handle_api_get_senser_data(client_sock);
        } else {
            handle_static_file(client_sock, path);
        }
    } else if (strcmp(method, "POST") == 0) {
        if (strcmp(path, "/create-image") == 0) {
            handle_api_create_image(client_sock);
        } else if (strcmp(path, "/upload-image-data") == 0) {
            handle_api_upload_image_data(client_sock, body);
        } else {
            send_http_response(client_sock, "HTTP/1.1 404 Not Found", "text/plain", "Not Found", 9);
        }
    } else {
        send_http_response(client_sock, "HTTP/1.1 405 Method Not Allowed", "text/plain", "Method Not Allowed", 18);
    }
}

// =================================================================
// --- スレッド関数 (Thread Functions) ---
// =================================================================
void* command_server_thread(void *arg) {
    SOCKET server_sock = create_listening_socket(COMMAND_PORT, 1);
    
    SOCKET client_sock = accept(server_sock, NULL, NULL);
    if(client_sock != INVALID_SOCKET) {
        pthread_mutex_lock(&g_socket_mutex);
        g_pico_command_socket = client_sock;
        pthread_mutex_unlock(&g_socket_mutex);
        printf("[COMMAND] PicoW connected.\n");
    }
    
    close_socket(server_sock);
    return NULL;
}

/**
 * @brief Picoから受信した1行分のデータを解釈し、対応する処理を行う
 * @param line_buffer ヌル終端された1行の文字列
 */
void process_pico_line(const char* line_buffer) {
    if (strncmp(line_buffer, "LOG:", 4) == 0) {
        printf("[PICO LOG] %s\n", line_buffer + 4);
    } 
    else if (strncmp(line_buffer, "DATA:", 5) == 0) {
        pthread_mutex_lock(&g_count_mutex);
        sscanf(line_buffer + 5, "%d,%d,%d,%d", 
               &g_senser_values[0], &g_senser_values[1], 
               &g_senser_values[2], &g_senser_values[3]);
        pthread_mutex_unlock(&g_count_mutex);
    }
    else if (strncmp(line_buffer, "ANGLE:", 6) == 0) {
        pthread_mutex_lock(&g_count_mutex);
        sscanf(line_buffer + 6, "%f", &g_current_angle);
        pthread_mutex_unlock(&g_count_mutex);
    }
}

/**
 * @brief 通常の行単位データ（LOG:, DATA:など）を受信して処理する
 * @param client_sock クライアントソケット
 * @param initial_buffer 最初に受信したデータが入ったバッファ
 * @param initial_len 最初に受信したデータの長さ
 */
void handle_line_based_data(SOCKET client_sock, char* initial_buffer, int initial_len) {
    char line_buffer[BUFFER_SIZE];
    int line_pos = 0;
    char* current_buffer = initial_buffer;
    int current_len = initial_len;
    
    // 最初に受信したデータと、その後の追加データをループで処理
    while (1) {
        for (int i = 0; i < current_len; ++i) {
            if (current_buffer[i] == '\n') {
                line_buffer[line_pos] = '\0';
                process_pico_line(line_buffer); // 1行処理する関数を呼び出し
                line_pos = 0;
            } else if (line_pos < BUFFER_SIZE - 1) {
                line_buffer[line_pos++] = current_buffer[i];
            }
        }

        // 追加のデータを受信
        int bytes_received = recv(client_sock, initial_buffer, BUFFER_SIZE - 1, 0);
        if (bytes_received <= 0) {
            return; // 接続が閉じたかエラー
        }
        current_buffer = initial_buffer;
        current_len = bytes_received;
    }
}

/**
 * @brief 画像データ (IMG_START:) を受信し、受信したバイト列をそのままバイナリファイルに保存する
 * @param client_sock クライアントソケット
 * @param initial_buffer 最初に受信したデータ（ヘッダーを含む）
 * @param initial_len 最初に受信したデータの長さ
 */
void handle_image_data(SOCKET client_sock, char* initial_buffer, int initial_len) {
    printf("[DATA] Image header detected. Switching to image receive mode.\n");

    char* number_start = initial_buffer + 10; // "IMG_START:" の直後
    char* data_start = NULL;
    
    long total_bytes_to_receive = strtol(number_start, &data_start, 10);
    if (total_bytes_to_receive <= 0 || !data_start || data_start == number_start) {
        printf("[DATA] Error: Invalid data size parsed.\n");
        return;
    }
    printf("[DATA] Expecting %ld bytes of data.\n", total_bytes_to_receive);

    char* received_data_buffer = (char*)malloc(total_bytes_to_receive);
    if (!received_data_buffer) {
        printf("[DATA] Error: Failed to allocate memory for data buffer.\n");
        return;
    }

    // 最初のパケットに含まれていたデータをコピー
    long initial_data_len = initial_len - (data_start - initial_buffer);
    memcpy(received_data_buffer, data_start, initial_data_len);
    
    // 残りのデータを受信
    long received_bytes = initial_data_len;
    while (received_bytes < total_bytes_to_receive) {
        int chunk = recv(client_sock, received_data_buffer + received_bytes, total_bytes_to_receive - received_bytes, 0);
        if (chunk <= 0) {
            printf("[DATA] Error: Connection closed while receiving data.\n");
            free(received_data_buffer);
            return;
        }
        received_bytes += chunk;
    }

    printf("[DATA] Full data received (%ld bytes).\n", received_bytes);

    // ★★★ 変更点: 受信したバイトデータを解釈せず、そのままバイナリファイルとして保存 ★★★
    FILE *fp = fopen("bin_files/received_data.bin", "wb"); // "wb" = バイナリ書き込みモード
    if (fp) {
        // received_data_buffer の内容を、received_bytes 分だけそのまま書き込む
        fwrite(received_data_buffer, 1, received_bytes, fp);
        fclose(fp);
        printf("[DATA] Saved %ld bytes to bin_files/received_data.bin\n", received_bytes);
    } else {
        printf("[DATA] Error: Failed to open file for writing.\n");
    }
    
    free(received_data_buffer);
}
/**
 * @brief データ受信用のメインスレッド関数
 */
void* data_server_thread(void *arg) {
    SOCKET server_sock = create_listening_socket(DATA_PORT, 1);

    while(1) {
        SOCKET client_sock = accept(server_sock, NULL, NULL);
        if (client_sock == INVALID_SOCKET) continue;

        printf("[DATA] Persistent data connection established with PicoW.\n");
        
        char buffer[BUFFER_SIZE];
        int bytes_received = recv(client_sock, buffer, BUFFER_SIZE - 1, 0);

        if (bytes_received > 0) {
            buffer[bytes_received] = '\0';
            
            // 最初のデータを見て、画像か通常データかを判断し、専門の関数に処理を委譲
            if (strncmp(buffer, "IMG_START:", 10) == 0) {
                handle_image_data(client_sock, buffer, bytes_received);
            } else {
                handle_line_based_data(client_sock, buffer, bytes_received);
            }
        }
        
        printf("[DATA] Data connection with PicoW closed.\n");
        close_socket(client_sock);
    }
    close_socket(server_sock);
    return NULL;
}

void* http_server_thread(void *arg) {
    SOCKET server_sock = create_listening_socket(HTTP_PORT, 5);
    
    while (1) {
        SOCKET client_sock = accept(server_sock, NULL, NULL);
        if (client_sock == INVALID_SOCKET) continue;

        char buffer[BUFFER_SIZE];
        int recv_size = recv(client_sock, buffer, BUFFER_SIZE - 1, 0);

        if (recv_size > 0) {
            buffer[recv_size] = '\0';
            char method[16], path[256];
            sscanf(buffer, "%s %s HTTP/1.1", method, path);

            char* body = NULL;
            if (strcmp(method, "POST") == 0) {
                const char* body_start = strstr(buffer, "\r\n\r\n");
                if (body_start) {
                    body_start += 4;
                    char* content_length_str = strstr(buffer, "Content-Length:");
                    if (content_length_str) {
                        long content_length = atol(content_length_str + 15);
                        long body_received_len = recv_size - (body_start - buffer);
                        
                        body = (char*)malloc(content_length + 1);
                        if (body) {
                            memcpy(body, body_start, body_received_len);
                            long remaining = content_length - body_received_len;
                            while (remaining > 0) {
                                int bytes_read = recv(client_sock, body + body_received_len, remaining, 0);
                                if (bytes_read <= 0) break;
                                remaining -= bytes_read;
                                body_received_len += bytes_read;
                            }
                            body[content_length] = '\0';
                        }
                    }
                }
            }
            
            // ★ 変更点: 新しいルーター関数を呼び出す
            http_request_router(client_sock, method, path, body);
            
            if (body) free(body);
        }
        close_socket(client_sock);
    }
    close_socket(server_sock);
    return NULL;
}

// =================================================================
// --- メイン関数 (Main) ---
// =================================================================
int main() {
    #ifdef _WIN32
        WSADATA wsaData;
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
            die_with_error("WSAStartup failed");
        }
    #endif

    char cwd[1024];
    if (getcwd(cwd, sizeof(cwd)) != NULL) {
        printf("[DEBUG] Current Working Directory: %s\n", cwd);
    } else {
        perror("[DEBUG] getcwd() error");
    }

    pthread_t http_tid, data_tid, command_tid;
    
    printf("[MAIN] Starting all servers...\n");
    pthread_create(&data_tid, NULL, data_server_thread, NULL);
    pthread_create(&command_tid, NULL, command_server_thread, NULL);
    pthread_create(&http_tid, NULL, http_server_thread, NULL);
    
    pthread_join(data_tid, NULL);
    pthread_join(command_tid, NULL);
    pthread_join(http_tid, NULL);
    
    #ifdef _WIN32
        WSACleanup();
    #endif
    return 0;
}