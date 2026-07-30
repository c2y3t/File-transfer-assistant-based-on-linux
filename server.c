#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <libgen.h>
#include <sys/wait.h>

// 全局配置
static char save_directory[MAX_PATH_LEN] = "./received_files";

// 处理文件接收
int handle_file_reception(int client_sock, const char* save_dir) {
    message_header_t header;
    file_info_t file_info;
    transfer_progress_t progress;
    char full_save_path[MAX_PATH_LEN];
    
    printf("开始处理文件接收...\n");
    
    // 设置接收超时
    struct timeval tv;
    tv.tv_sec = 30;  // 30秒超时
    tv.tv_usec = 0;
    setsockopt(client_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    
    while (1) {
        // 接收消息头
        if (receive_message_header(client_sock, &header) < 0) {
            printf("接收消息头失败\n");
            return -1;
        }
        
        // 发送确认
        if (send_ack(client_sock) < 0) {
            printf("警告: 发送确认失败\n");
        }

        if (send_ack(client_sock) < 0) {
            if (errno == EPIPE || errno == ECONNRESET) {
                printf("客户端已关闭连接，停止发送确认\n");
                break; // 跳出循环
            } else {
            printf("警告: 发送确认失败\n");
            }
        }
        
        printf("处理消息类型: %u\n", header.type);
        
        // 根据消息类型处理
        switch (header.type) {
            case MSG_FILE_INFO: {
                printf("开始接收文件信息结构体...\n");
                
                // 接收文件信息结构体
                ssize_t received = recv(client_sock, &file_info, sizeof(file_info_t), MSG_WAITALL);
                if (received != sizeof(file_info_t)) {
                    printf("错误: 接收文件信息结构体失败，期望: %zu, 实际: %zd, 错误: %s\n", 
                           sizeof(file_info_t), received, strerror(errno));
                    return -1;
                }
                
                // 验证校验和
                uint32_t calculated_checksum = calculate_checksum(&file_info, sizeof(file_info_t));
                if (calculated_checksum != header.checksum) {
                    printf("错误: 文件信息校验失败 (计算: 0x%x, 期望: 0x%x)\n", 
                           calculated_checksum, header.checksum);
                    return -1;
                }
                
                printf("✓ 文件信息接收成功: %s (%lu bytes)\n", file_info.filename, file_info.file_size);
                
                // 构建保存路径
                if (file_info.relative_path[0] != '\0') {
                    snprintf(full_save_path, sizeof(full_save_path) - 1, 
                            "%s/%s", save_dir, file_info.relative_path);
                } else {
                    snprintf(full_save_path, sizeof(full_save_path) - 1, 
                            "%s/%s", save_dir, file_info.filename);
                }
                full_save_path[sizeof(full_save_path) - 1] = '\0';
                
                printf("准备接收文件到: %s\n", full_save_path);
                
                // 创建目录（如果需要）
                char* dir_path = strdup(full_save_path);
                char* dir_name = dirname(dir_path);
                if (create_directory(dir_name) < 0) {
                    printf("警告: 无法创建目录 %s\n", dir_name);
                }
                free(dir_path);
                
                // 初始化进度
                init_progress(&progress, file_info.file_size);
                strncpy(progress.current_file, file_info.filename, MAX_FILENAME_LEN - 1);
                progress.current_file[MAX_FILENAME_LEN - 1] = '\0';
                
                // 发送确认
                if (send_ack(client_sock) < 0) {
                    printf("警告: 发送文件信息确认失败\n");
                }
                
                // 接收文件数据
                printf("开始接收文件数据...\n");
                if (receive_file_data(client_sock, full_save_path, file_info.file_size, &progress) < 0) {
                    ERROR_RETURN("接收文件数据失败", -1);
                }
                
                // 设置文件属性
                if (chmod(full_save_path, file_info.file_mode) < 0) {
                    printf("警告: 设置文件权限失败: %s\n", strerror(errno));
                }
                
                struct utimbuf times;
                times.actime = file_info.modify_time;
                times.modtime = file_info.modify_time;
                if (utime(full_save_path, &times) < 0) {
                    printf("警告: 设置文件时间失败: %s\n", strerror(errno));
                }
                
                printf("✓ 文件接收完成: %s\n", full_save_path);
                break;
            }
                
            case MSG_DIR_INFO: {
                printf("开始接收目录信息结构体...\n");
                
                // 接收目录信息结构体
                ssize_t received = recv(client_sock, &file_info, sizeof(file_info_t), MSG_WAITALL);
                if (received != sizeof(file_info_t)) {
                    printf("错误: 接收目录信息结构体失败，期望: %zu, 实际: %zd\n", 
                           sizeof(file_info_t), received);
                    return -1;
                }
                
                // 验证校验和
                uint32_t calculated_checksum = calculate_checksum(&file_info, sizeof(file_info_t));
                if (calculated_checksum != header.checksum) {
                    printf("错误: 目录信息校验失败\n");
                    return -1;
                }
                
                if (!file_info.is_directory) {
                    ERROR_RETURN("意外的消息类型: 期望目录", -1);
                }
                
                // 创建目录
                if (file_info.relative_path[0] != '\0') {
                    snprintf(full_save_path, sizeof(full_save_path) - 1, 
                            "%s/%s", save_dir, file_info.relative_path);
                } else {
                    snprintf(full_save_path, sizeof(full_save_path) - 1, 
                            "%s/%s", save_dir, file_info.filename);
                }
                full_save_path[sizeof(full_save_path) - 1] = '\0';
                
                if (create_directory(full_save_path) < 0) {
                    printf("警告: 无法创建目录 %s\n", full_save_path);
                }
                
                printf("创建目录: %s\n", full_save_path);
                
                // 设置目录权限
                if (chmod(full_save_path, file_info.file_mode) < 0) {
                    printf("警告: 设置目录权限失败: %s\n", strerror(errno));
                }
                
                // 发送确认
                if (send_ack(client_sock) < 0) {
                    printf("警告: 发送目录信息确认失败\n");
                }
                break;
            }
                
            case MSG_TRANSFER_COMPLETE:
                printf("传输完成消息已接收，传输结束\n");
                return 0;
                
            case MSG_ACK:
                printf("收到确认消息\n");
                break;
                
            default:
                printf("错误: 未知的消息类型: %u\n", header.type);
                printf("已知的消息类型:\n");
                printf("  1 = MSG_FILE_INFO\n");
                printf("  2 = MSG_FILE_DATA\n"); 
                printf("  3 = MSG_DIR_INFO\n");
                printf("  4 = MSG_TRANSFER_COMPLETE\n");
                printf("  5 = MSG_ACK\n");
                printf("  6 = MSG_ERROR\n");
                return -1;
        }
    }
    
    // 重置超时
    tv.tv_sec = 0;
    setsockopt(client_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    
    return 0;
}

// 处理客户端连接
void handle_client(int client_sock, const char* save_dir) {
    struct sockaddr_in client_addr;
    socklen_t addr_len = sizeof(client_addr);
    
    // 获取客户端信息
    if (getpeername(client_sock, (struct sockaddr*)&client_addr, &addr_len) == 0) {
        printf("\n=== 接收到来自 %s 的连接 ===\n", inet_ntoa(client_addr.sin_addr));
    }
    
    // 处理传输
    int result = handle_file_reception(client_sock, save_dir);
    
    if (result < 0) {
        printf("文件接收处理失败\n");
    } else {
        printf("文件接收处理完成\n");
    }
    
    close(client_sock);
    printf("客户端连接已关闭\n");
}

// 启动服务器
int start_server(const char* save_dir) {
    int server_sock, client_sock;
    struct sockaddr_in server_addr, client_addr;
    socklen_t addr_len = sizeof(client_addr);
    
    // 设置保存目录
    if (save_dir) {
        strncpy(save_directory, save_dir, sizeof(save_directory) - 1);
        save_directory[sizeof(save_directory) - 1] = '\0';
    }
    
    // 创建保存目录
    if (create_directory(save_directory) < 0) {
        printf("警告: 无法创建保存目录 %s，使用当前目录\n", save_directory);
        strcpy(save_directory, ".");
    }
    
    // 创建socket
    server_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (server_sock < 0) {
        ERROR_EXIT("创建socket失败");
    }
    
    // 设置socket选项（允许地址重用）
    int reuse = 1;
    if (setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
        close(server_sock);
        ERROR_EXIT("设置socket选项失败");
    }
    
    // 绑定地址
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(TRANSFER_PORT);
    server_addr.sin_addr.s_addr = INADDR_ANY;
    
    if (bind(server_sock, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        close(server_sock);
        ERROR_EXIT("绑定端口失败");
    }
    
    // 开始监听
    if (listen(server_sock, 5) < 0) {
        close(server_sock);
        ERROR_EXIT("监听失败");
    }
    
    // 显示服务器信息
    char local_ip[16];
    if (get_local_ip(local_ip, sizeof(local_ip)) == 0) {
        printf("服务器启动成功\n");
        printf("监听地址: %s:%d\n", local_ip, TRANSFER_PORT);
    } else {
        printf("服务器启动成功\n");
        printf("监听端口: %d\n", TRANSFER_PORT);
    }
    printf("保存目录: %s\n", save_directory);
    printf("等待客户端连接...\n");

    // 创建子进程启动发现服务
    pid_t discovery_pid = fork();
    if (discovery_pid == 0) {
        // 子进程 - 启动发现服务
        start_discovery_service();
        exit(0);
    } else if (discovery_pid > 0) {
        printf("发现服务已启动 (PID: %d)\n", discovery_pid);
    } else {
        printf("警告: 无法启动发现服务\n");
    }
    
    while (1) {
        // 接受客户端连接
        client_sock = accept(server_sock, (struct sockaddr*)&client_addr, &addr_len);
        if (client_sock < 0) {
            perror("接受连接失败");
            continue;
        }
        
        // 创建子进程处理客户端
        pid_t pid = fork();
        if (pid == 0) {
            // 子进程
            close(server_sock);
            handle_client(client_sock, save_directory);
            exit(0);
        } else if (pid > 0) {
            // 父进程
            close(client_sock);
            
            // 回收僵尸进程
            while (waitpid(-1, NULL, WNOHANG) > 0);
        } else {
            perror("创建子进程失败");
            close(client_sock);
        }
    }
    
    close(server_sock);
    return 0;
}

int main(int argc, char* argv[]) {
    printf("=== 文件传输服务器 ===\n");
    printf("用法: %s [保存目录]\n", argv[0]);
    printf("示例:\n");
    printf("  %s                       # 使用默认目录 ./received_files\n", argv[0]);
    printf("  %s /home/user/downloads  # 指定保存目录\n", argv[0]);
    
    const char* save_dir = (argc > 1) ? argv[1] : NULL;
    
    return start_server(save_dir);
}
//编辑于20267/30