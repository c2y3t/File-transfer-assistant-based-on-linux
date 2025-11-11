#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <arpa/inet.h>

#define DISCOVERY_PORT 8888
#define DISCOVERY_TIMEOUT 3

// 获取本机IP地址
int get_local_ip(char* ip_buffer, size_t buffer_size) {
    struct ifaddrs *ifaddr, *ifa;
    
    if (getifaddrs(&ifaddr) == -1) {
        return -1;
    }
    
    // 优先选择非回环的IPv4地址
    for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == NULL) {
            continue;
        }
        
        int family = ifa->ifa_addr->sa_family;
        
        // 只关注IPv4地址
        if (family == AF_INET) {
            struct sockaddr_in* addr = (struct sockaddr_in*)ifa->ifa_addr;
            const char* ip = inet_ntoa(addr->sin_addr);
            
            // 跳过回环地址和虚拟接口
            if (strcmp(ifa->ifa_name, "lo") != 0 && 
                strncmp(ifa->ifa_name, "docker", 6) != 0 &&
                strncmp(ifa->ifa_name, "veth", 4) != 0 &&
                strncmp(ifa->ifa_name, "virbr", 5) != 0) {
                
                if (strncmp(ip, "127.", 4) != 0 && 
                    strncmp(ip, "169.254.", 8) != 0) {
                    
                    strncpy(ip_buffer, ip, buffer_size - 1);
                    ip_buffer[buffer_size - 1] = '\0';
                    freeifaddrs(ifaddr);
                    return 0;
                }
            }
        }
    }
    
    // 如果没有找到合适的IP，使用回环地址
    strncpy(ip_buffer, "10.0.2.1", buffer_size - 1);
    ip_buffer[buffer_size - 1] = '\0';
    
    freeifaddrs(ifaddr);
    return 0;
}

// 获取本机主机名
int get_local_hostname(char* hostname_buffer, size_t buffer_size) {
    if (gethostname(hostname_buffer, buffer_size) < 0) {
        strncpy(hostname_buffer, "unknown", buffer_size - 1);
        hostname_buffer[buffer_size - 1] = '\0';
        return -1;
    }
    hostname_buffer[buffer_size - 1] = '\0';
    return 0;
}

// 发送发现请求
int send_discovery_request(int sock) {
    struct sockaddr_in broadcast_addr;
    char request[256];
    char hostname[256];
    char ip[16];
    
    // 获取本机信息
    if (get_local_hostname(hostname, sizeof(hostname)) < 0) {
        strcpy(hostname, "unknown");
    }
    
    if (get_local_ip(ip, sizeof(ip)) < 0) {
        strcpy(ip, "0.0.0.0");
    }
    
    // 准备发现请求包
    snprintf(request, sizeof(request), "DISCOVER_REQUEST:%s:%s:%d", 
             hostname, ip, TRANSFER_PORT);
    
    // 设置广播地址
    memset(&broadcast_addr, 0, sizeof(broadcast_addr));
    broadcast_addr.sin_family = AF_INET;
    broadcast_addr.sin_port = htons(DISCOVERY_PORT);
    broadcast_addr.sin_addr.s_addr = INADDR_BROADCAST;
    
    // 设置广播权限
    int broadcast_enable = 1;
    if (setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &broadcast_enable, sizeof(broadcast_enable)) < 0) {
        perror("设置广播权限失败");
        return -1;
    }
    
    // 发送广播
    if (sendto(sock, request, strlen(request), 0, 
               (struct sockaddr*)&broadcast_addr, sizeof(broadcast_addr)) < 0) {
        perror("发送发现请求失败");
        return -1;
    }
    
    printf("发送发现请求: %s\n", request);
    return 0;
}

// 发送发现响应
int send_discovery_response(int sock, struct sockaddr_in* client_addr) {
    char response[256];
    char hostname[256];
    char ip[16];
    
    // 获取本机信息
    if (get_local_hostname(hostname, sizeof(hostname)) < 0) {
        strcpy(hostname, "unknown");
    }
    
    if (get_local_ip(ip, sizeof(ip)) < 0) {
        strcpy(ip, "0.0.0.0");
    }
    
    // 准备响应包
    snprintf(response, sizeof(response), "DISCOVER_RESPONSE:%s:%s:%d", 
             hostname, ip, TRANSFER_PORT);
    
    // 发送响应
    if (sendto(sock, response, strlen(response), 0, 
               (struct sockaddr*)client_addr, sizeof(*client_addr)) < 0) {
        perror("发送发现响应失败");
        return -1;
    }
    
    printf("发送发现响应给 %s: %s\n", inet_ntoa(client_addr->sin_addr), response);
    return 0;
}

// 解析发现响应
int parse_discovery_response(const char* response, device_info_t* device) {
    // 格式: DISCOVER_RESPONSE:hostname:ip:port
    if (strncmp(response, "DISCOVER_RESPONSE:", 18) != 0) {
        return -1;
    }
    
    char* hostname = (char*)response + 18;
    char* ip = strchr(hostname, ':');
    if (!ip) return -1;
    
    *ip = '\0';
    ip++;
    
    char* port_str = strchr(ip, ':');
    if (!port_str) return -1;
    
    *port_str = '\0';
    port_str++;
    
    // 填充设备信息
    strncpy(device->hostname, hostname, sizeof(device->hostname) - 1);
    device->hostname[sizeof(device->hostname) - 1] = '\0';
    
    strncpy(device->ip, ip, sizeof(device->ip) - 1);
    device->ip[sizeof(device->ip) - 1] = '\0';
    
    device->last_seen = time(NULL);
    
    return 0;
}

// 监听发现响应
int listen_discovery_responses(int sock, device_info_t* devices, int max_devices, int timeout_sec) {
    fd_set readfds;
    struct timeval tv;
    struct sockaddr_in from_addr;
    socklen_t addr_len = sizeof(from_addr);
    char buffer[256];
    int count = 0;
    time_t start_time = time(NULL);
    
    printf("等待设备响应 (超时: %d秒)...\n", timeout_sec);
    
    // 设置接收超时
    tv.tv_sec = timeout_sec;
    tv.tv_usec = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    
    while (count < max_devices) {
        // 检查超时
        if (difftime(time(NULL), start_time) > timeout_sec) {
            break;
        }
        
        FD_ZERO(&readfds);
        FD_SET(sock, &readfds);
        
        tv.tv_sec = 1;
        tv.tv_usec = 0;
        
        int ret = select(sock + 1, &readfds, NULL, NULL, &tv);
        if (ret < 0) {
            perror("select错误");
            break;
        }
        
        if (ret == 0) {
            continue; // 超时，继续等待
        }
        
        // 接收响应
        ssize_t len = recvfrom(sock, buffer, sizeof(buffer) - 1, 0, 
                              (struct sockaddr*)&from_addr, &addr_len);
        if (len <= 0) {
            continue;
        }
        
        buffer[len] = '\0';
        
        // 解析响应
        device_info_t device;
        if (parse_discovery_response(buffer, &device) == 0) {
            // 检查是否已存在
            int exists = 0;
            for (int i = 0; i < count; i++) {
                if (strcmp(devices[i].ip, device.ip) == 0) {
                    exists = 1;
                    devices[i].last_seen = time(NULL);
                    break;
                }
            }
            
            if (!exists) {
                memcpy(&devices[count], &device, sizeof(device_info_t));
                printf("发现设备: %s (%s)\n", device.hostname, device.ip);
                count++;
            }
        }
    }
    
    return count;
}

// 处理发现请求
int handle_discovery_request(int sock, const char* request, struct sockaddr_in* from_addr) {
    // 验证请求格式: DISCOVER_REQUEST:hostname:ip:port
    if (strncmp(request, "DISCOVER_REQUEST:", 17) != 0) {
        return -1;
    }
    
    printf("处理发现请求来自 %s: %s\n", inet_ntoa(from_addr->sin_addr), request);
    
    // 发送响应
    return send_discovery_response(sock, from_addr);
}

// 启动发现服务（服务器端）
int start_discovery_service(void) {
    int sock;
    struct sockaddr_in server_addr;
    
    // 创建socket
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        perror("创建发现服务socket失败");
        return -1;
    }
    
    // 设置地址重用
    int reuse = 1;
    if (setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
        perror("设置地址重用失败");
        close(sock);
        return -1;
    }
    
    // 绑定地址
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(DISCOVERY_PORT);
    server_addr.sin_addr.s_addr = INADDR_ANY;
    
    if (bind(sock, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("绑定发现端口失败");
        close(sock);
        return -1;
    }
    
    printf("发现服务启动，监听端口: %d\n", DISCOVERY_PORT);
    
    while (1) {
        struct sockaddr_in from_addr;
        socklen_t addr_len = sizeof(from_addr);
        char buffer[256];
        
        ssize_t len = recvfrom(sock, buffer, sizeof(buffer) - 1, 0, 
                              (struct sockaddr*)&from_addr, &addr_len);
        if (len > 0) {
            buffer[len] = '\0';
            handle_discovery_request(sock, buffer, &from_addr);
        }
    }
    
    close(sock);
    return 0;
}

// 发现设备（客户端）
int discover_devices(device_info_t* devices, int max_devices, int timeout_sec) {
    int sock;
    int count = 0;
    
    // 创建socket
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        perror("创建发现socket失败");
        return -1;
    }
    
    // 设置接收超时
    struct timeval tv;
    tv.tv_sec = timeout_sec;
    tv.tv_usec = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    
    // 发送发现请求
    if (send_discovery_request(sock) < 0) {
        close(sock);
        return -1;
    }
    
    // 监听响应
    count = listen_discovery_responses(sock, devices, max_devices, timeout_sec);
    
    close(sock);
    return count;
}

// 自动发现并选择设备
int auto_discover_and_select(device_info_t* selected_device) {
    device_info_t devices[MAX_DEVICES];
    
    printf("正在扫描局域网设备...\n");
    int count = discover_devices(devices, MAX_DEVICES, DISCOVERY_TIMEOUT);
    
    if (count == 0) {
        printf("未发现任何设备\n");
        return -1;
    }
    
    printf("\n发现 %d 个设备:\n", count);
    printf("┌─────┬─────────────────┬─────────────────────┐\n");
    printf("│ 序号 │ IP地址          │ 主机名              │\n");
    printf("├─────┼─────────────────┼─────────────────────┤\n");
    
    for (int i = 0; i < count; i++) {
        printf("│ %3d │ %-15s │ %-19s │\n", 
               i + 1, devices[i].ip, devices[i].hostname);
    }
    printf("└─────┴─────────────────┴─────────────────────┘\n");
    
    if (count == 1) {
        // 只有一个设备，自动选择
        memcpy(selected_device, &devices[0], sizeof(device_info_t));
        printf("自动选择设备: %s (%s)\n", selected_device->hostname, selected_device->ip);
        return 0;
    }
    
    // 让用户选择
    printf("请选择目标设备 (1-%d), 或输入 0 退出: ", count);
    
    int choice;
    if (scanf("%d", &choice) != 1 || choice < 1 || choice > count) {
        printf("无效选择\n");
        return -1;
    }
    
    memcpy(selected_device, &devices[choice - 1], sizeof(device_info_t));
    printf("已选择设备: %s (%s)\n", selected_device->hostname, selected_device->ip);
    
    // 清除输入缓冲区
    int c;
    while ((c = getchar()) != '\n' && c != EOF);
    
    return 0;
}

#ifdef DISCOVERY_TEST
// 测试函数
int main(int argc, char* argv[]) {
    if (argc == 1) {
        // 服务器模式 - 启动发现服务
        printf("启动发现服务...\n");
        return start_discovery_service();
    } else {
        // 客户端模式 - 发现设备
        device_info_t devices[MAX_DEVICES];
        int count = discover_devices(devices, MAX_DEVICES, DISCOVERY_TIMEOUT);
        
        printf("\n发现 %d 个设备:\n", count);
        for (int i = 0; i < count; i++) {
            printf("%d. %s (%s)\n", i + 1, devices[i].hostname, devices[i].ip);
        }
        
        if (count > 0) {
            device_info_t selected;
            if (auto_discover_and_select(&selected) == 0) {
                printf("已选择: %s (%s)\n", selected.hostname, selected.ip);
            }
        }
        
        return 0;
    }
}
#endif