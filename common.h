#ifndef COMMON_H
#define COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <time.h>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netdb.h>
#include <ifaddrs.h>
#include <dirent.h>
#include <pthread.h>
#include <errno.h>
#include <fcntl.h>
#include <utime.h>
#include <libgen.h>
#include <sys/wait.h>

// 常量定义
#define MAX_PATH_LEN 1024
#define MAX_FILENAME_LEN 256
#define CHUNK_SIZE (64 * 1024)  // 64KB 块大小

#define DISCOVERY_PORT 8888
#define TRANSFER_PORT 8889
#define MAX_DEVICES 10
#define PROTOCOL_MAGIC 0xABCD1234

// 消息类型
typedef enum {
    MSG_FILE_INFO = 1,
    MSG_FILE_DATA,
    MSG_DIR_INFO,
    MSG_TRANSFER_COMPLETE,
    MSG_ACK,
    MSG_ERROR
} message_type_t;

static inline const char* message_type_name(uint32_t type) {
    switch (type) {
        case MSG_FILE_INFO: return "文件信息";
        case MSG_FILE_DATA: return "文件数据";
        case MSG_DIR_INFO: return "目录信息";
        case MSG_TRANSFER_COMPLETE: return "传输完成";
        case MSG_ACK: return "确认消息";
        case MSG_ERROR: return "错误消息";
        default: return "未知消息";
    }
}

// 协议头（使用packed确保字节对齐）
// #pragma pack(push, 1)  // 精确控制字节对齐
typedef struct {
    uint32_t magic;
    uint32_t type; 
    uint32_t length;
    uint32_t checksum;
} message_header_t;
// #pragma pack(pop)


// 文件信息
typedef struct {
    char filename[MAX_FILENAME_LEN];
    char relative_path[MAX_PATH_LEN];
    uint64_t file_size;
    uint32_t file_mode;
    uint64_t modify_time;
    bool is_directory;
} file_info_t;

// 文件数据块
typedef struct {
    uint64_t offset;
    uint32_t data_length;
    uint8_t data[CHUNK_SIZE];
} file_data_t;

// 传输进度
typedef struct {
    uint64_t total_size;
    uint64_t transferred;
    uint64_t current_file_size;
    uint64_t current_file_transferred;
    double progress;
    double speed;
    double average_speed;
    time_t start_time;
    time_t last_update;
    char current_file[MAX_FILENAME_LEN];
} transfer_progress_t;

// 设备信息
typedef struct {
    char ip[INET_ADDRSTRLEN];
    char hostname[256];
    time_t last_seen;
} device_info_t;

// 错误处理宏
#define ERROR_EXIT(msg) do { \
    fprintf(stderr, "ERROR: %s (%s:%d) - %s\n", msg, __FILE__, __LINE__, strerror(errno)); \
    exit(EXIT_FAILURE); \
} while(0)

#define ERROR_RETURN(msg, ret) do { \
    fprintf(stderr, "ERROR: %s (%s:%d) - %s\n", msg, __FILE__, __LINE__, strerror(errno)); \
    return ret; \
} while(0)

// 字节序转换函数声明（移除重复声明）
static inline uint32_t htonl_32(uint32_t hostlong) {
    return htonl(hostlong);
}

// static inline uint32_t ntohl_32(uint32_t netlong) {
//     return ntohl(netlong);
// }

static inline uint32_t ntohl_32(uint64_t netlong) {
#ifdef __APPLE__
    return ntohll(netlong);  // macOS 有原生 64 位转换函数，正确
#else
    return ntohl(netlong);
#endif
}

static inline uint64_t htonl_64(uint64_t hostlong) {
    // 对于64位，使用系统提供的函数或手动转换
    #ifdef __APPLE__
        return htonll(hostlong);
    #else
        // 手动转换
        uint32_t high = (uint32_t)(hostlong >> 32);
        uint32_t low = (uint32_t)(hostlong & 0xFFFFFFFF);
        high = htonl(high);
        low = htonl(low);
        return ((uint64_t)low << 32) | high;
    #endif
}


static inline uint64_t ntohl_64(uint64_t netlong) {
#ifdef __APPLE__
    return ntohll(netlong);  // macOS 有原生 64 位转换函数，正确
#else
    // 手动转换：拆分→转换→交换高低位拼接
    uint32_t high = (uint32_t)(netlong >> 32);  // 高 32 位
    uint32_t low = (uint32_t)(netlong & 0xFFFFFFFF);  // 低 32 位
    
    high = ntohl(high);  // 32 位网络序→主机序
    low = ntohl(low);    // 32 位网络序→主机序
    
    // 关键修复：交换高低位后拼接（高 32 位用原 low 转换后的值，低 32 位用原 high 转换后的值）
    return ((uint64_t)high << 32) | low;
#endif
}

// 工具函数
uint32_t calculate_checksum(const void* data, size_t length);
void print_progress(transfer_progress_t* progress, struct timespec *start, struct timespec *end);
void update_progress(transfer_progress_t* progress, uint64_t transferred, struct timespec *start, struct timespec *end);
void init_progress(transfer_progress_t* progress, uint64_t total_size);

// 文件传输核心函数
int send_message_header(int sock, uint32_t type, uint32_t length, uint32_t checksum);
int receive_message_header(int sock, message_header_t* header);
int send_file_info(int sock, const char* filepath, const char* base_path);
int send_file_data(int sock, const char* filepath, transfer_progress_t* progress);
int receive_file_info(int sock, file_info_t* file_info);
int receive_file_data(int sock, const char* filepath, uint64_t file_size, transfer_progress_t* progress);
int send_directory_info(int sock, const char* dirpath, const char* base_path);
int send_transfer_complete(int sock);
int wait_for_transfer_complete(int sock);
int send_ack(int sock);
int wait_for_ack(int sock);

// 目录操作
int create_directory(const char* path);
uint64_t calculate_directory_size(const char* path);
void get_safe_filepath(char* dest, size_t dest_size, const char* save_dir, const char* filename);

// 设备发现
int get_local_ip(char* ip_buffer, size_t buffer_size);
int get_local_hostname(char* hostname_buffer, size_t buffer_size);
int discover_devices(device_info_t* devices, int max_devices, int timeout_sec);

// 服务器函数
int start_server(const char* save_dir);
void handle_client(int client_sock, const char* save_dir);

// 客户端函数
int transfer_to_server(const char* server_ip, const char* source_path, const char* target_path);
int connect_to_server(const char* server_ip);
int transfer_single_file(int sock, const char* filepath, const char* target_path, transfer_progress_t* progress);
int transfer_directory_tree(int sock, const char* dirpath, const char* target_path, transfer_progress_t* progress);

#endif