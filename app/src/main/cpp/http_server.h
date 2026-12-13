#pragma once

namespace http_server {

/** 启动（或重启）监听 0.0.0.0:port。返回 0 表示成功。 */
int start(int port);

/** 设置通道占用表：slots[i] 为第 i 路对应的通道号（0 起），-1 表示不可用。 */
void set_channel_order(const int *slots, int count);

void stop();

bool is_running();

int port();

int client_count();

/** 三路订阅数之和。 */
int total_subscribers();

}   // namespace http_server
