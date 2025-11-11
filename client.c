#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/time.h>

// 连接到服务器
// 修改 connect_to_server 函数
int connect_to_server(const char* server_ip) {
    int sock;
    struct sockaddr_in server_addr;
    
    printf("创建socket...\n");
    sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        ERROR_RETURN("创建socket失败", -1);
    }
    
    // 设置socket选项
    int timeout = 5000; // 5秒超�?
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    
    printf("设置服务器地址: %s:%d\n", server_ip, TRANSFER_PORT);
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(TRANSFER_PORT);
    
    if (inet_pton(AF_INET, server_ip, &server_addr.sin_addr) <= 0) {
        close(sock);
        fprintf(stderr, "错误: 无效的IP地址: %s\n", server_ip);
        return -1;
    }
    
    printf("连接服务�?...\n");
    if (connect(sock, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        close(sock);
        fprintf(stderr, "错误: 连接服务器失�?: %s\n", strerror(errno));
        return -1;
    }
    
    printf("�? 连接成功，socket fd: %d\n", sock);
    
    // // 测试连接
    // char test_buffer[] = "TEST";
    // ssize_t test_sent = send(sock, test_buffer, sizeof(test_buffer), MSG_NOSIGNAL);
    // if (test_sent < 0) {
    //     printf("警告: 连接测试失败: %s\n", strerror(errno));
    // } else {
    //     printf("�? 连接测试通过\n");
    // }
    
    return sock;
}

// 在客户端添加协议验证
int verify_protocol(int sock) {
    printf("开始协议验�?...\n");
    
    // 发送测试消息头
    message_header_t test_header;
    test_header.magic = htonl(PROTOCOL_MAGIC);
    test_header.type = htonl(MSG_ACK);  // 使用ACK类型进行测试
    test_header.length = htonl(0);
    test_header.checksum = htonl(0);
    
    printf("发送测试消息头...\n");
    ssize_t sent = send(sock, &test_header, sizeof(test_header), MSG_NOSIGNAL);
    if (sent != sizeof(test_header)) {
        printf("错误: 协议验证失败，发送测试头错误: %s\n", strerror(errno));
        return -1;
    }
    
    printf("等待服务器响�?...\n");
    
    // 设置接收超时
    struct timeval tv;
    tv.tv_sec = 3;
    tv.tv_usec = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    
    char response[16];
    ssize_t received = recv(sock, response, sizeof(response), 0);
    if (received > 0) {
        printf("�? 协议验证成功，服务器响应正常\n");
    } else if (received == 0) {
        printf("错误: 服务器关闭连接\n");
        return -1;
    } else {
        printf("警告: 协议验证无响应，继续尝试...\n");
    }
    
    // 重置超时
    tv.tv_sec = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    
    return 0;
}

// 传输单个文件
int transfer_single_file(int sock, const char* filepath, const char* target_path, transfer_progress_t* progress) {
    (void)target_path; // 标记参数为已使用
    
    struct stat file_stat;
    struct timeval start_time, end_time;
    double elapsed;
    
    if (lstat(filepath, &file_stat) < 0) {
        ERROR_RETURN("获取文件信息失败", -1);
    }
    
    if (S_ISDIR(file_stat.st_mode)) {
        ERROR_RETURN("路径是目录，请使用目录传�?", -1);
    }
    
    gettimeofday(&start_time, NULL);
    
    printf("开始传输文�?: %s\n", filepath);
    printf("文件大小: %lu bytes (%.2f MB)\n", file_stat.st_size, 
           (double)file_stat.st_size / 1024.0 / 1024.0);
    
    // 1. 发送文件信�?
    if (send_file_info(sock, filepath, NULL) < 0) {
        ERROR_RETURN("发送文件信息失�?", -1);
    }
    
    printf("等待服务器确认文件信�?...\n");
    
    // 2. 等待服务器确�?
    if (wait_for_ack(sock) < 0) {
        printf("错误: 未收到文件信息确认，传输失败\n");
        return -1;
    }
    printf("�? 收到文件信息确认\n");
    
    // 3. 发送文件数�?
    printf("开始发送文件数�?...\n");
    if (send_file_data(sock, filepath, progress) < 0) {
        ERROR_RETURN("发送文件数据失�?", -1);
    }
    
    printf("等待服务器确认文件数�?...\n");
    
    // 4. 等待数据确认
    if (wait_for_ack(sock) < 0) {
        printf("警告: 未收到文件数据确认\n");
    } else {
        printf("�? 收到文件数据确认\n");
    }
    
    // 5. 发送传输完成消�?
    printf("发送传输完成消�?...\n");
    if (send_transfer_complete(sock) < 0) {
        printf("警告: 发送完成消息失败\n");
    } else {
        printf("�? 传输完成消息已发送\n");
    }
    
    gettimeofday(&end_time, NULL);
    
    // 计算传输统计
    elapsed = (end_time.tv_sec - start_time.tv_sec) + 
             (end_time.tv_usec - start_time.tv_usec) / 1000000.0;
    
    double avg_speed = (elapsed > 0) ? file_stat.st_size / elapsed / 1024.0 : 0;
    
    printf("\n�? 文件传输完成!\n");
    printf("传输统计:\n");
    printf("  - 文件大小: %.2f KB\n", (double)file_stat.st_size / 1024.0);
    printf("  - 传输时间: %.2f 秒\n", elapsed);
    printf("  - 平均速度: %.2f KB/s\n", avg_speed);
    // printf("  - 平均速度: %.2f KB/s\n", avg_speed );
    
    return 0;
}


int transfer_directory_tree(int sock, const char* dirpath, const char* target_path, transfer_progress_t* progress) {
    (void)target_path; // 标记参数为已使用
    
    struct stat dir_stat;
    struct timeval start_time, end_time;
    double elapsed;
    
    if (lstat(dirpath, &dir_stat) < 0) {
        ERROR_RETURN("获取目录信息失败", -1);
    }
    
    if (!S_ISDIR(dir_stat.st_mode)) {
        ERROR_RETURN("路径不是目录", -1);
    }
    
    gettimeofday(&start_time, NULL);
    
    uint64_t total_size = calculate_directory_size(dirpath);
    printf("开始传输目�?: %s\n", dirpath);
    printf("目录大小: %lu bytes (%.2f MB)\n", total_size, 
           (double)total_size / 1024.0 / 1024.0);
    
    // 关键修复：使�? dirpath 的父目录作为基路径，而不�? dirpath 本身
    char base_path[MAX_PATH_LEN];
    char* last_slash = strrchr(dirpath, '/');
    
    if (last_slash) {
        // 如果路径包含斜杠，提取父目录
        strncpy(base_path, dirpath, last_slash - dirpath);
        base_path[last_slash - dirpath] = '\0';
    } else {
        // 如果路径不包含斜杠，使用当前目录
        strcpy(base_path, ".");
    }
    
    printf("使用基路�?: %s\n", base_path);
    
    // 传输目录 - 使用父目录作为基路径
    if (transfer_directory(sock, dirpath, base_path, progress) < 0) {
        ERROR_RETURN("传输目录失败", -1);
    }
    
    // 发送传输完成消�?
    printf("发送传输完成消�?...\n");
    if (send_transfer_complete(sock) < 0) {
        ERROR_RETURN("发送完成消息失�?", -1);
    }
    
    gettimeofday(&end_time, NULL);
    
    // 计算传输统计
    elapsed = (end_time.tv_sec - start_time.tv_sec) + 
             (end_time.tv_usec - start_time.tv_usec) / 1000000.0;
    
    double avg_speed = (elapsed > 0) ? total_size / elapsed / 1024.0 : 0;
    
    printf("\n�? 目录传输完成!\n");
    printf("传输统计:\n");
    printf("  - 总大�?: %.2f MB\n", (double)total_size / 1024.0 / 1024.0);
    printf("  - 传输时间: %.2f 秒\n", elapsed);
    printf("  - 平均速度: %.2f KB/s\n", avg_speed);
    printf("  - 平均速度: %.2f MB/s\n", avg_speed / 1024.0);
    
    return 0;
}

// 主传输函数?
int transfer_to_server(const char* server_ip, const char* source_path, const char* target_path) {
    int sock;
    struct stat path_stat;
    transfer_progress_t progress;
    
    printf("检查源路径: %s\n", source_path);
    
    // 检查源路径
    if (lstat(source_path, &path_stat) < 0) {
        fprintf(stderr, "错误: 源路径不存在: %s\n", source_path);
        return -1;
    }
    
    // 连接到服务器
    sock = connect_to_server(server_ip);
    if (sock < 0) {
        return -1;
    }
    
    printf("连接成功，开始传�?...\n");
    
    // 初始化进�?
    if (S_ISDIR(path_stat.st_mode)) {
        uint64_t total_size = calculate_directory_size(source_path);
        if (total_size == 0) {
            printf("警告: 目录为空或无法计算大小\n");
            total_size = 1; // 避免除零错误
        }
        init_progress(&progress, total_size);
        printf("目录总大�?: %lu bytes\n", total_size);
    } else {
        init_progress(&progress, path_stat.st_size);
        printf("文件大小: %lu bytes\n", path_stat.st_size);
    }
    
    // 开始传�?
    int result;
    if (S_ISDIR(path_stat.st_mode)) {
        printf("传输目录: %s\n", source_path);
        result = transfer_directory_tree(sock, source_path, target_path, &progress);
    } else {
        printf("传输文件: %s\n", source_path);
        result = transfer_single_file(sock, source_path, target_path, &progress);
    }
    
    if (result == 0) {
        printf("�? 传输成功完成\n");
    } else {
        printf("�? 传输失败\n");
    }
    
    // 关闭连接
    close(sock);
    printf("连接已关闭\n");
    
    return result;
}


// 在client.c的main函数中修�?
int main(int argc, char* argv[]) {
    printf("=== 文件传输客户�? ===\n");
    
    if (argc < 3) {
        show_usage(argv[0]);
        return 1;
    }
    
    const char* server_ip = argv[1];
    const char* source_path = argv[2];
    const char* target_path = (argc >= 4) ? argv[3] : "./";
    
    device_info_t selected_device;
    
    // 处理自动发现
    if (strcmp(server_ip, "auto") == 0) {
        if (auto_discover_and_select(&selected_device) < 0) {
            return 1;
        }
        server_ip = selected_device.ip;
    }
    
    printf("服务�?: %s\n", server_ip);
    printf("源路�?: %s\n", source_path);
    printf("目标路径: %s\n", target_path);
    printf("开始传�?...\n");
    
    return transfer_to_server(server_ip, source_path, target_path);
}

// 更新使用说明
void show_usage(const char* program_name) {
    printf("用法: %s <服务器IP|auto> <源路�?> [目标路径]\n", program_name);
    printf("示例:\n");
    printf("  %s 192.168.1.100 file.txt              # 传输文件到指定IP\n", program_name);
    printf("  %s 192.168.1.100 /path/to/dir          # 传输文件到指定IP\n", program_name);
    printf("  %s auto file.txt                       # 自动发现设备并传输文件\n", program_name);
    // printf("  %s 192.168.1.100 /path/to/dir /save    # 传输目录到指定路径\n", program_name);
    printf("  %s auto /path/to/dir                   # 自动发现设备并传输目录\n", program_name);
}