#include "common.h"
#include <sys/time.h>
#include <utime.h>
#include <time.h>

// 计算校验和
uint32_t calculate_checksum(const void* data, size_t length) {
    const uint8_t* bytes = (const uint8_t*)data;
    uint32_t sum = 0;
    
    for (size_t i = 0; i < length; i++) {
        sum = (sum << 5) - sum + bytes[i];
    }
    
    return sum;
}

// 初始化进度
void init_progress(transfer_progress_t* progress, uint64_t total_size) {
    if (!progress) return;
    
    memset(progress, 0, sizeof(transfer_progress_t));
    progress->total_size = total_size;
    progress->start_time = time(NULL);
    progress->last_update = progress->start_time;
}

// 更新进度
void update_progress(transfer_progress_t* progress, uint64_t transferred, struct timespec *start, struct timespec *end) {
    double static total_time = 0.0;
    if (!progress) return;
    
    progress->transferred = transferred;
    
    if (progress->total_size > 0) {
        progress->progress = ((double)progress->transferred * 1.0) / progress->total_size * 100.0;
    }
    
    // 计算速度
    time_t current_time = time(NULL);
    double elapsed = (end->tv_sec - start->tv_sec) + (end->tv_nsec - start->tv_nsec) / 1e9;
    total_time += elapsed;
    if (elapsed >= 0.0) {
        progress->speed =  (double)progress->current_file_transferred / elapsed / 1024.0;
        progress->average_speed = (double)progress->transferred / total_time / 1024.0;
        progress->last_update = current_time;
    }
}

// 显示进度
void print_progress(transfer_progress_t* progress, struct timespec *start, struct timespec *end) {

    if (!progress || progress->total_size == 0) return;
    
    double remaining = 0;
    
    if (progress->average_speed > 0 && progress->progress < 100.0) {
        remaining = (double)(progress->total_size - progress->transferred) / (progress->average_speed * 1024.0);
    }
    
    printf("\r进度: %6.1f%% | 速度: %7.1f KB/s | 平均: %7.1f KB/s | 已传输: %7.1f KB/%7.1f MB | 剩余: %7.3f秒\n",
          progress->progress, 
          progress->speed, progress->average_speed,
          progress->transferred / 1024.0,
          progress->transferred / 1024.0 / 1024.0,
          remaining);
    fflush(stdout);
}

// 创建目录
int create_directory(const char* path) {
    char temp_path[MAX_PATH_LEN];
    char* p = NULL;
    size_t len;

    strncpy(temp_path, path, sizeof(temp_path) - 1);
    temp_path[sizeof(temp_path) - 1] = '\0';
    
    len = strlen(temp_path);
    if (temp_path[len-1] == '/') {
        temp_path[len-1] = '\0';
    }
    
    for (p = temp_path + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(temp_path, 0755) != 0 && errno != EEXIST) {
                return -1;
            }
            *p = '/';
        }
    }
    
    if (mkdir(temp_path, 0755) != 0 && errno != EEXIST) {
        return -1;
    }
    
    return 0;
}

// 计算目录大小
uint64_t calculate_directory_size(const char* path) {
    struct stat statbuf;
    uint64_t total_size = 0;
    
    if (lstat(path, &statbuf) < 0) {
        return 0;
    }
    
    if (S_ISDIR(statbuf.st_mode)) {
        DIR* dir = opendir(path);
        if (!dir) return 0;
        
        struct dirent* entry;
        while ((entry = readdir(dir)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                continue;
            }
            
            char fullpath[MAX_PATH_LEN];
            snprintf(fullpath, sizeof(fullpath), "%s/%s", path, entry->d_name);
            total_size += calculate_directory_size(fullpath);
        }
        closedir(dir);
    } else {
        total_size = (uint64_t)statbuf.st_size;
    }
    
    return total_size;
}

// 发送消息头
int send_message_header(int sock, uint32_t type, uint32_t length, uint32_t checksum) {
    message_header_t header;
    
    // 直接使用标准htonl函数
    header.magic = htonl(PROTOCOL_MAGIC);
    header.type = htonl(type);
    header.length = htonl(length); 
    header.checksum = htonl(checksum);
    
    printf("发送消息头: magic=0x%x\n", PROTOCOL_MAGIC);
    
    // 使用MSG_NOSIGNAL避免SIGPIPE
    ssize_t sent = send(sock, &header, sizeof(header), MSG_NOSIGNAL);
    if (sent != sizeof(header)) {
        printf("错误: 发送失败，错误: %s\n", strerror(errno));
        
        if (errno == ECONNRESET) {
            printf("服务器重置连接，检查:\n");
            printf("1. 服务器是否运行\n");
            printf("2. 协议魔数是否匹配\n");
        }
        return -1;
    }
    
    return 0;
}

// 接收消息头
int receive_message_header(int sock, message_header_t* header) {
    ssize_t received = recv(sock, header, sizeof(message_header_t), MSG_WAITALL);
    if (received != sizeof(message_header_t)) {
        printf("，期望: %zu, 实际: %zd, 错误: %s\n", 
               sizeof(message_header_t), received, strerror(errno));
        return -1;
    }
    
    // 转换为主机字节序
    header->magic = ntohl(header->magic);
    header->type = ntohl(header->type);
    header->length = ntohl(header->length);
    header->checksum = ntohl(header->checksum);
    
    const char* type_name = message_type_name(header->type);
    
    printf("接收消息头: magic=0x%x, type=%u(%s), length=%u, checksum=0x%x\n", 
           header->magic, header->type, type_name, header->length, header->checksum);
    
    if (header->magic != PROTOCOL_MAGIC) {
        printf("错误: 无效的消息魔数 (收到: 0x%x, 期望: 0x%x)\n", 
               header->magic, PROTOCOL_MAGIC);
        return -1;
    }
    
    return 0;
}

// 发送确认
int send_ack(int sock) {
    return send_message_header(sock, MSG_ACK, 0, 0);
}

// 等待确认
int wait_for_ack(int sock) {
    message_header_t header;
    
    if (receive_message_header(sock, &header) < 0) {
        ERROR_RETURN("等待确认失败", -1);
    }
    
    if (header.type != MSG_ACK) {
        ERROR_RETURN("意外的消息类型(期望确认)", -1);
    }
    
    return 0;
}

// 发送文件信息
int send_file_info(int sock, const char* filepath, const char* base_path) {
    struct stat file_stat;
    file_info_t file_info;
    
    if (lstat(filepath, &file_stat) < 0) {
        ERROR_RETURN("获取文件信息失败", -1);
    }
    
    // 设置文件信息
    const char* filename = strrchr(filepath, '/');
    if (filename) {
        filename++;
    } else {
        filename = filepath;
    }
    
    strncpy(file_info.filename, filename, MAX_FILENAME_LEN - 1);
    file_info.filename[MAX_FILENAME_LEN - 1] = '\0';
    
    // 计算相对路径
    if (base_path && strncmp(filepath, base_path, strlen(base_path)) == 0) {
        const char* relative_path = filepath + strlen(base_path);
        if (*relative_path == '/') relative_path++;
        strncpy(file_info.relative_path, relative_path, MAX_PATH_LEN - 1);
    } else {
        file_info.relative_path[0] = '\0';
    }
    file_info.relative_path[MAX_PATH_LEN - 1] = '\0';
    
    file_info.file_size = file_stat.st_size;
    file_info.file_mode = file_stat.st_mode;
    file_info.modify_time = file_stat.st_mtime;
    file_info.is_directory = S_ISDIR(file_stat.st_mode);
    
    uint32_t checksum = calculate_checksum(&file_info, sizeof(file_info_t));
    
    printf("发送文件信息: %s, 大小: %lu, 校验和: 0x%x\n", 
           filename, file_info.file_size, checksum);
    
    // 发送消息头
    if (send_message_header(sock, MSG_FILE_INFO, sizeof(file_info_t), checksum) < 0) {
        ERROR_RETURN("发送文件信息头失败", -1);
    }
    
    printf("发送文件信息结构体，大小: %zu\n", sizeof(file_info_t));
    
    // 发送文件信息结构体
    ssize_t sent = send(sock, &file_info, sizeof(file_info_t), 0);
    if (sent != sizeof(file_info_t)) {
        printf("错误: 发送文件信息结构体失败，期望: %zu, 实际: %zd, 错误: %s\n", 
               sizeof(file_info_t), sent, strerror(errno));
        return -1;
    }
    
    printf("✓ 文件信息发送完成\n");
    return 0;
}

// 发送文件数据
int send_file_data(int sock, const char* filepath, transfer_progress_t* progress) {
    int fd = open(filepath, O_RDONLY);
    if (fd < 0) {
        ERROR_RETURN("打开文件失败", -1);
    }
    
    struct timespec start, end;
    message_header_t header;
    file_data_t file_data;
    ssize_t bytes_read;
    uint64_t total_sent = 0;
    int block_count = 0;
    struct timeval last_display_time;
    gettimeofday(&last_display_time, NULL);
    
    printf("开始发送文件数据...\n");
    clock_gettime(CLOCK_MONOTONIC, &start);  // 高精度计时开始
    
    while ((bytes_read = read(fd, file_data.data, CHUNK_SIZE)) > 0) {
        // 设置数据块信息
        file_data.offset = total_sent;
        file_data.data_length = (uint32_t)bytes_read;
        
        // 计算校验和
        uint32_t checksum = calculate_checksum(file_data.data, file_data.data_length);
        
        // 发送消息头
        if (send_message_header(sock, MSG_FILE_DATA, 
                               sizeof(uint64_t) + sizeof(uint32_t) + file_data.data_length, 
                               checksum) < 0) {
            close(fd);
            ERROR_RETURN("发送数据块头失败", -1);
        }
        
        
        uint64_t net_offset = htonl(file_data.offset);
        uint32_t net_length = htonl(file_data.data_length);

        if (send(sock, &net_offset, sizeof(uint64_t), 0) != sizeof(uint64_t)) {
            close(fd);
            ERROR_RETURN("发送偏移量失败", -1);
        }
        
        if (send(sock, &net_length, sizeof(uint32_t), 0) != sizeof(uint32_t)) {
            close(fd);
            ERROR_RETURN("发送数据长度失败", -1);
        }
        
        // 发送数据
        if (send(sock, file_data.data, file_data.data_length, 0) != file_data.data_length) {
            close(fd);
            ERROR_RETURN("发送文件数据失败", -1);
        }
        
        total_sent += (uint64_t)bytes_read;
        block_count++;
        
        // 更新进度
        if (progress) {
            clock_gettime(CLOCK_MONOTONIC, &end);    // 高精度计时结束
            progress->current_file_transferred = (uint64_t)bytes_read;
            update_progress(progress, total_sent, &start, &end);
            
            // 每0.1秒显示一次进度
            struct timeval current_time;
            gettimeofday(&current_time, NULL);
            double elapsed = (end.tv_sec - start.tv_sec) + (end.tv_nsec - start.tv_nsec) / 1e9;
            if (elapsed >= 0.1 || total_sent == progress->current_file_size) {
                print_progress(progress, &start, &end);
                last_display_time = current_time;
            }
        }
        
        // 小延迟，避免发送过快导致网络拥塞
        usleep(1000);
    }
    
    close(fd);
    
    if (bytes_read < 0) {
        ERROR_RETURN("读取文件失败", -1);
    }
    
    // 最终显示
    if (progress) {
        print_progress(progress, &start, &end);
        printf("\n");
    }
    
    printf("文件数据发送完成: %d 个数据块, 总共 %lu 字节\n", block_count, total_sent);
    return 0;
}

// 接收文件信息
int receive_file_info(int sock, file_info_t* file_info) {
    // 这个函数现在只接收文件信息结构体，不接收消息头
    // 消息头应该在调用此函数之前已经接收
    
    ssize_t received = recv(sock, file_info, sizeof(file_info_t), MSG_WAITALL);
    if (received != sizeof(file_info_t)) {
        printf("错误: 接收文件信息结构体失败，期望: %zu, 实际: %zd, 错误: %s\n", 
               sizeof(file_info_t), received, strerror(errno));
        return -1;
    }
    
    printf("✓ 文件信息结构体接收成功\n");
    return 0;
}

// 接收文件数据
int receive_file_data(int sock, const char* filepath, uint64_t file_size, transfer_progress_t* progress) {
    int fd = open(filepath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        ERROR_RETURN("创建文件失败", -1);
    }
    
    struct timespec start, end;
    message_header_t header;
    uint64_t offset;
    uint64_t static last_offset = 0;
    uint64_t static curr_offset = 0;
    uint32_t data_length;
    uint64_t total_received = 0;
    // uint64_t static total_received = 0;
    int block_count = 0;
    uint8_t buffer[CHUNK_SIZE];
    struct timeval last_display_time;
    gettimeofday(&last_display_time, NULL);
    
    printf("开始接收文件数据...\n");
    // file_size += file_size;
    printf("期望文件大小: %lu bytes\n", file_size);
    clock_gettime(CLOCK_MONOTONIC, &start);  // 高精度计时开始
    while (total_received < file_size) {
        block_count++;
        
        // 接收消息头
        if (receive_message_header(sock, &header) < 0) {
            printf("错误: 接收消息头失败，包号: %d\n", block_count);
            close(fd);
            ERROR_RETURN("接收消息头失败", -1);
        }
        
        if (header.type != MSG_FILE_DATA) {
            printf("错误: 意外的消息类型: %u\n", header.type);
            close(fd);
            ERROR_RETURN("意外的消息类型", -1);
        }
        
        // 接收偏移量
        ssize_t len = recv(sock, &offset, sizeof(uint64_t), MSG_WAITALL);
        if (len <= 0) {
            printf("错误: 接收偏移量失败，包号: %d\n", block_count);
            close(fd);
            ERROR_RETURN("接收偏移量失败", -1);
        }
        
        offset = ntohl_64(offset);

        // 接收数据长度
        len = recv(sock, &data_length, sizeof(uint32_t), MSG_WAITALL);
        if (len <= 0) {
            printf("错误: 接收数据长度失败，包号: %d\n", block_count);
            close(fd);
            ERROR_RETURN("接收数据长度失败", -1);
        }
        data_length = ntohl_32(data_length);
        
        printf("接收数据包 %d: 偏移量 %lu, 数据长度 %u\n", block_count, offset, data_length);
        
        // 接收数据
        uint32_t remaining = data_length;
        ssize_t total_received_data = 0;
        
        while (remaining > 0) {
            len = recv(sock, buffer + total_received_data, remaining, 0);
            if (len <= 0) {
                printf("错误: 接收文件数据失败，包号: %d\n", block_count);
                close(fd);
                ERROR_RETURN("接收文件数据失败", -1);
            }
            remaining -= (uint32_t)len;
            total_received_data += len;
        }
        
        // 验证校验和
        uint32_t calculated_checksum = calculate_checksum(buffer, data_length);
        if (calculated_checksum != header.checksum) {
            printf("错误: 数据包 %d 校验失败\n", block_count);
            close(fd);
            ERROR_RETURN("数据校验失败", -1);
        }
        
        // 定位并写入文件
        if (lseek(fd, (off_t)offset, SEEK_SET) < 0) {
            printf("错误: 文件定位失败，偏移量: %lu\n", offset);
            close(fd);
            ERROR_RETURN("文件定位失败", -1);
        }
        
        ssize_t written = write(fd, buffer, data_length);
        if (written != (ssize_t)data_length) {
            printf("错误: 写入文件失败，期望: %u, 实际: %zd\n", data_length, written);
            close(fd);
            ERROR_RETURN("写入文件失败", -1);
        }
        
        // 确保数据写入磁盘
        if (fsync(fd) < 0) {
            printf("警告: 文件同步失败\n");
        }
        
        total_received += data_length;
        // total_receiveds += total_received;
        // 更新进度
        if (progress) {
            clock_gettime(CLOCK_MONOTONIC, &end);  // 高精度计时结束
            progress->current_file_transferred = data_length;
            progress->transferred = total_received;
            update_progress(progress, progress->transferred, &start, &end);
            // 每0.1秒显示一次进度
            struct timeval current_time;
            gettimeofday(&current_time, NULL);
            double elapsed = (end.tv_sec - start.tv_sec) + (end.tv_nsec - start.tv_nsec) / 1e9;
            if (elapsed >= 0.1 || total_received >= file_size) {
                print_progress(progress, &start, &end);
                last_display_time = current_time;
            }
        }
        
        printf("数据包 %d 处理完成，总接收: %lu/%lu bytes (%.1f%%)\n", 
               block_count, total_received, file_size,
               (double)total_received / file_size * 100.0);
    }
    
    close(fd);
    
    // 最终显示
    if (progress) {
        print_progress(progress, &start, &end);
        printf("\n");
    }
    
    printf("文件接收完成: 总大小 %lu bytes, 数据包数: %d\n", total_received, block_count);
    
    // 验证文件大小
    struct stat final_stat;
    if (stat(filepath, &final_stat) == 0) {
        printf("最终文件验证: 实际大小: %ld bytes\n", (long)final_stat.st_size);
        if ((uint64_t)final_stat.st_size != file_size) {
            printf("警告: 文件大小不匹配! 期望: %lu, 实际: %ld\n", 
                   file_size, (long)final_stat.st_size);
        }
    }

    return 0;
}



// 添加文件验证函数
int verify_file_transfer(const char* filepath, uint64_t expected_size, 
                        uint64_t received_size, int block_count) {
    struct stat file_stat;
    
    printf("开始文件验证...\n");
    
    if (stat(filepath, &file_stat) < 0) {
        printf("错误: 无法获取文件信息: %s\n", strerror(errno));
        return -1;
    }
    
    uint64_t actual_size = (uint64_t)file_stat.st_size;
    
    printf("=== 文件验证报告 ===\n");
    printf("文件路径: %s\n", filepath);
    printf("期望大小: %lu bytes (%.2f MB)\n", expected_size, (double)expected_size / 1024.0 / 1024.0);
    printf("接收总量: %lu bytes (%.2f MB)\n", received_size, (double)received_size / 1024.0 / 1024.0);
    printf("实际大小: %lu bytes (%.2f MB)\n", actual_size, (double)actual_size / 1024.0 / 1024.0);
    printf("数据包数: %d\n", block_count);
    
    int errors = 0;
    
    // 检查接收总量与期望大小
    if (received_size != expected_size) {
        printf("   错误: 接收总量与期望大小不匹配\n");
        printf("   差异: %ld bytes\n", (long)(expected_size - received_size));
        errors++;
    } else {
        printf("✓ 接收总量验证通过\n");
    }
    
    // 检查文件系统大小与接收总量
    if (actual_size != received_size) {
        printf("   错误: 文件大小与接收总量不匹配\n");
        printf("   差异: %ld bytes\n", (long)(received_size - actual_size));
        errors++;
    } else {
        printf("✓ 文件大小验证通过\n");
    }
    
    // 检查文件系统大小与期望大小
    if (actual_size != expected_size) {
        printf("   错误: 文件大小与期望大小不匹配\n");
        printf("   差异: %ld bytes\n", (long)(expected_size - actual_size));
        errors++;
    } else {
        printf("✓ 期望大小验证通过\n");
    }
    
    if (errors == 0) {
        printf("✓ 所有验证通过! 文件传输成功\n");
        return 0;
    } else {
        printf("  发现 %d 个错误，文件传输失败\n", errors);
        return -1;
    }
}

// 发送目录信息
int send_directory_info(int sock, const char* dirpath, const char* base_path) {
    struct stat dir_stat;
    file_info_t file_info;
    
    if (lstat(dirpath, &dir_stat) < 0) {
        ERROR_RETURN("获取目录信息失败", -1);
    }
    
    // 设置目录信息
    const char* dirname = strrchr(dirpath, '/');
    if (dirname) {
        dirname++;
    } else {
        dirname = dirpath;
    }
    
    strncpy(file_info.filename, dirname, MAX_FILENAME_LEN - 1);
    file_info.filename[MAX_FILENAME_LEN - 1] = '\0';
    
    // 计算相对路径
    if (base_path && strncmp(dirpath, base_path, strlen(base_path)) == 0) {
        const char* relative_path = dirpath + strlen(base_path);
        if (*relative_path == '/') relative_path++;
        strncpy(file_info.relative_path, relative_path, MAX_PATH_LEN - 1);
    } else {
        file_info.relative_path[0] = '\0';
    }
    file_info.relative_path[MAX_PATH_LEN - 1] = '\0';
    
    file_info.file_size = 0;
    file_info.file_mode = dir_stat.st_mode;
    file_info.modify_time = dir_stat.st_mtime;
    file_info.is_directory = true;
    
    uint32_t checksum = calculate_checksum(&file_info, sizeof(file_info_t));
    
    // 发送消息头
    if (send_message_header(sock, MSG_DIR_INFO, sizeof(file_info_t), checksum) < 0) {
        ERROR_RETURN("发送目录信息头失败", -1);
    }
    
    // 发送目录信息
    if (send(sock, &file_info, sizeof(file_info_t), 0) != sizeof(file_info_t)) {
        ERROR_RETURN("发送目录信息失败", -1);
    }
    
    printf("发送目录信息: %s\n", dirname);
    return 0;
}

// 传输目录
int transfer_directory(int sock, const char* dirpath, const char* base_path, transfer_progress_t* progress) {
    DIR* dir;
    struct dirent* entry;
    struct stat statbuf;
    
    printf("传输目录: %s\n", dirpath);
    
    // 发送目录信息
    if (send_directory_info(sock, dirpath, base_path) < 0) {
        printf("错误: 发送目录信息失败: %s\n", dirpath);
        return -1;
    }
    
    // 等待确认
    if (wait_for_ack(sock) < 0) {
        printf("警告: 未收到目录确认\n");
    }
    
    dir = opendir(dirpath);
    if (!dir) {
        printf("错误: 无法打开目录: %s\n", dirpath);
        return -1;
    }
    
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        
        char fullpath[MAX_PATH_LEN];
        snprintf(fullpath, sizeof(fullpath), "%s/%s", dirpath, entry->d_name);
        
        if (lstat(fullpath, &statbuf) < 0) {
            printf("警告: 无法获取文件信息: %s\n", fullpath);
            continue;
        }
        
        if (S_ISDIR(statbuf.st_mode)) {
            // 递归处理子目录
            if (transfer_directory(sock, fullpath, base_path, progress) < 0) {
                closedir(dir);
                return -1;
            }
        } else {
            // 传输文件
            printf("传输文件: %s (%lu bytes)\n", entry->d_name, (uint64_t)statbuf.st_size);
            
            if (send_file_info(sock, fullpath, base_path) < 0) {
                printf("错误: 发送文件信息失败: %s\n", fullpath);
                closedir(dir);
                return -1;
            }
            
            // 等待确认
            if (wait_for_ack(sock) < 0) {
                printf("警告: 未收到文件信息确认\n");
            }
            
            if (send_file_data(sock, fullpath, progress) < 0) {
                printf("错误: 发送文件数据失败: %s\n", fullpath);
                closedir(dir);
                return -1;
            }
            
            // 等待确认
            if (wait_for_ack(sock) < 0) {
                printf("警告: 未收到文件数据确认\n");
            }
        }
    }
    
    closedir(dir);
    return 0;
}

// 发送传输完成消息
int send_transfer_complete(int sock) {
    return send_message_header(sock, MSG_TRANSFER_COMPLETE, 0, 0);
}

// 等待传输完成
int wait_for_transfer_complete(int sock) {
    message_header_t header;
    
    if (receive_message_header(sock, &header) < 0) {
        ERROR_RETURN("等待完成消息失败", -1);
    }
    
    if (header.type != MSG_TRANSFER_COMPLETE) {
        ERROR_RETURN("意外的完成消息类型", -1);
    }
    
    printf("传输完成消息已接收\n");
    return 0;
}