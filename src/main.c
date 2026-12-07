#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <syslog.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>

// --- Глобальные настройки и данные ---
static char COM_DEVICE[64] = "/dev/com0";
static int BAUDRATE = 115200;
static char TCP_HOST[64] = "127.0.0.1";
static int TCP_PORT = 33000;
static unsigned char MY_ADDRESS = 167;
static int DEBUG_MODE = 0; // По умолчанию выключен

static volatile int keep_running = 1;
int com_fd = -1;
int tcp_fd = -1;

// --- Функция расчета CRC-16/MODBUS ---
unsigned short crc16(const unsigned char *buf, int len)
{
    unsigned short crc = 0xFFFF;
    for (int i = 0; i < len; i++)
    {
        crc ^= buf[i];
        for (int j = 0; j < 8; j++)
        {
            if (crc & 0x0001)
                crc = (crc >> 1) ^ 0xA001;
            else
                crc >>= 1;
        }
    }
    return crc;
}

// --- Обработчик сигналов ---
void handle_sigint(int sig)
{
    (void)sig;
    keep_running = 0;
}

// --- Парсинг конфига ---
void load_config(const char *filename)
{
    FILE *f = fopen(filename, "r");
    if (!f)
    {
        syslog(LOG_WARNING, "Config file %s not found, using defaults.", filename);
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f))
    {
        char key[64], val[128];
        if (sscanf(line, "%63[^=]=%127s", key, val) == 2)
        {
            if (strcmp(key, "COM_DEVICE") == 0)
            {
                strncpy(COM_DEVICE, val, sizeof(COM_DEVICE) - 1);
                COM_DEVICE[sizeof(COM_DEVICE) - 1] = '\0';
            }
            else if (strcmp(key, "BAUDRATE") == 0)
                BAUDRATE = atoi(val);
            else if (strcmp(key, "TCP_HOST") == 0)
            {
                strncpy(TCP_HOST, val, sizeof(TCP_HOST) - 1);
                TCP_HOST[sizeof(TCP_HOST) - 1] = '\0';
            }
            else if (strcmp(key, "TCP_PORT") == 0)
                TCP_PORT = atoi(val);
            else if (strcmp(key, "MY_ADDRESS") == 0)
                MY_ADDRESS = (unsigned char)atoi(val);
            else if (strcmp(key, "DEBUG") == 0)
                DEBUG_MODE = atoi(val);
        }
    }
    fclose(f);
}

// --- Настройка COM-порта ---
int setup_com(const char *device, int baud)
{
    int fd = open(device, O_RDWR | O_NOCTTY | O_NDELAY);
    if (fd == -1)
        return -1;

    struct termios options;
    tcgetattr(fd, &options);

    speed_t speed;
    if (baud == 9600)
        speed = B9600;
    else if (baud == 115200)
        speed = B115200;
    else
        speed = B115200;

    cfsetispeed(&options, speed);
    cfsetospeed(&options, speed);

    // Настройка кадра 8N1 и отключение аппаратного потока / сброса линии при закрытии
    options.c_cflag &= ~PARENB;
    options.c_cflag &= ~CSTOPB;
    options.c_cflag &= ~CSIZE;
    options.c_cflag |= CS8;
#ifdef CRTSCTS
    options.c_cflag &= ~CRTSCTS;
#endif
    options.c_cflag &= ~HUPCL;
    options.c_cflag |= (CLOCAL | CREAD);

    // Полностью "сырой" бинарный режим без подмены 0x0D -> 0x0A и обрезки битов
    options.c_lflag &= ~(ICANON | ECHO | ECHOE | ECHOK | ECHONL | ISIG | IEXTEN);
    options.c_iflag &= ~(IXON | IXOFF | IXANY | ICRNL | INLCR | IGNCR | ISTRIP | BRKINT | PARMRK | INPCK | IGNBRK);
    options.c_oflag &= ~OPOST;

    // Неблокирующее чтение сразу по приходу любого количества байт
    options.c_cc[VMIN] = 1;
    options.c_cc[VTIME] = 0;

    tcsetattr(fd, TCSANOW, &options);
    tcflush(fd, TCIOFLUSH); // Очистка старого мусора в буфере драйвера при старте

    return fd;
}

// --- Подключение к TCP ---
int connect_tcp(const char *host, int port)
{
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0)
        return -1;

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    inet_pton(AF_INET, host, &server_addr.sin_addr);

    if (connect(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0)
    {
        close(sock);
        return -1;
    }
    return sock;
}

// --- Отправка в TCP и получение ответа ---
int send_to_tcp_and_get_response(const unsigned char *data, int len, unsigned char *response, int max_resp_len)
{
    if (tcp_fd < 0)
        return -1;
    if (send(tcp_fd, data, len, 0) < 0)
        return -1;

    struct pollfd pfd = {.fd = tcp_fd, .events = POLLIN};
    int ret = poll(&pfd, 1, 1000); // 1 сек таймаут
    if (ret <= 0)
        return -1;

    int n = recv(tcp_fd, response, max_resp_len, 0);
    return n;
}

// --- Вспомогательная функция для вывода дампа в лог ---
void log_hex(const char *prefix, const unsigned char *buf, int len)
{
    if (!DEBUG_MODE)
        return;
    char hex_str[1024] = {0};
    int offset = 0;
    for (int i = 0; i < len && offset < (int)sizeof(hex_str) - 4; i++)
    {
        offset += snprintf(hex_str + offset, sizeof(hex_str) - offset, "%02X ", buf[i]);
    }
    syslog(LOG_DEBUG, "%s: %s", prefix, hex_str);
}

// --- Главный цикл ---
int main(void)
{
    openlog("radiobridge", LOG_PID | LOG_CONS, LOG_DAEMON);
    syslog(LOG_INFO, "Starting radiobridge...");
    printf("Radiobridge starting...\n");

    load_config("/etc/radiobridge.conf");
    printf("Config loaded: COM=%s, TCP=%s:%d, Addr=%d, Debug=%d\n",
           COM_DEVICE, TCP_HOST, TCP_PORT, MY_ADDRESS, DEBUG_MODE);

    signal(SIGINT, handle_sigint);
    signal(SIGTERM, handle_sigint);

    com_fd = setup_com(COM_DEVICE, BAUDRATE);
    if (com_fd < 0)
    {
        syslog(LOG_ERR, "Failed to open %s: %s", COM_DEVICE, strerror(errno));
        printf("Error: Failed to open %s: %s\n", COM_DEVICE, strerror(errno));
        return 1;
    }
    printf("COM port opened successfully.\n");

    tcp_fd = connect_tcp(TCP_HOST, TCP_PORT);
    if (tcp_fd < 0)
    {
        syslog(LOG_ERR, "Failed to connect to TCP %s:%d", TCP_HOST, TCP_PORT);
        printf("Error: Failed to connect to TCP %s:%d\n", TCP_HOST, TCP_PORT);
        close(com_fd);
        return 1;
    }
    printf("TCP connected successfully.\n");

    unsigned char rx_buf[2048];
    int rx_len = 0;

    while (keep_running)
    {
        // --- Проверка TCP ---
        if (tcp_fd < 0)
        {
            printf("TCP disconnected. Attempting to reconnect...\n");
            syslog(LOG_WARNING, "TCP disconnected, reconnecting...");
            sleep(5);
            tcp_fd = connect_tcp(TCP_HOST, TCP_PORT);
            if (tcp_fd >= 0)
            {
                printf("TCP reconnected.\n");
                syslog(LOG_INFO, "TCP reconnected.");
            }
            continue;
        }

        struct pollfd fds[1] = {
            {.fd = com_fd, .events = POLLIN}};

        int ret = poll(fds, 1, 500);
        if (ret < 0)
        {
            if (errno == EINTR)
                continue;
            break;
        }

        if (fds[0].revents & POLLIN)
        {
            int n = read(com_fd, rx_buf + rx_len, sizeof(rx_buf) - rx_len);
            if (n > 0)
            {
                rx_len += n;
                log_hex("COM RX RAW", &rx_buf[rx_len - n], n);

                int i = 0;
                while (i + 6 <= rx_len)
                {
                    unsigned short func = (rx_buf[i + 4] << 8) | rx_buf[i + 5];

                    // Ищем сигнатуру: 00 <ADDR> 00 <ADDR> и код функции 0x0003 (запрос) или 0x0103 (ответ)
                    if (rx_buf[i] != 0x00 || rx_buf[i + 2] != 0x00 ||
                        rx_buf[i + 1] != rx_buf[i + 3] ||
                        (func != 0x0003 && func != 0x0103))
                    {
                        i++;
                        continue;
                    }

                    // Ждем полный заголовок (20 байт минимально)
                    if (i + 20 > rx_len)
                        break;

                    unsigned char addr = rx_buf[i + 1];
                    unsigned short data_len = (rx_buf[i + 16] << 8) | rx_buf[i + 17];

                    if (data_len > 1024)
                    { // Защита от мусора
                        i++;
                        continue;
                    }

                    int full_len = 18 + data_len + 2;
                    if (i + full_len > rx_len)
                        break; // Ждем остальные байты этого пакета

                    unsigned short calc_crc = crc16(&rx_buf[i], 18 + data_len);
                    unsigned short rx_crc = (rx_buf[i + full_len - 2] << 8) | rx_buf[i + full_len - 1];
                    const char *pkt_type = (func == 0x0003) ? "REQ" : "RESP";

                    if (calc_crc != rx_crc)
                    {
                        syslog(LOG_WARNING, "[CRC ERR] %s addr=%d, len=%d (calc=%04X, rx=%04X)",
                               pkt_type, addr, data_len, calc_crc, rx_crc);
                        i++;
                        continue;
                    }

                    // Если пакет валидный, но не для нашего адреса — логируем для мониторинга эфира
                    if (addr != MY_ADDRESS)
                    {
                        syslog(LOG_INFO, "[OTHER %s] addr=%d, data_len=%d, CRC=OK", pkt_type, addr, data_len);
                        printf("[OTHER %s] addr=%d, data_len=%d, CRC=OK\n", pkt_type, addr, data_len);
                        i += full_len;
                        continue;
                    }

                    // Если пришел ответ (0x0103) с нашим же адресом — логируем и не шлем в TCP
                    if (func == 0x0103)
                    {
                        syslog(LOG_INFO, ">>> [MY RESP] addr=%d, data_len=%d, CRC=OK", addr, data_len);
                        printf(">>> [MY RESP] addr=%d, data_len=%d, CRC=OK\n", addr, data_len);
                        i += full_len;
                        continue;
                    }

                    // Валидный запрос (0x0003) именно для нашего адреса (MY_ADDRESS)
                    syslog(LOG_INFO, ">>> [MY REQ] addr=%d, data_len=%d, CRC=OK -> sending to TCP", addr, data_len);
                    printf(">>> [MY REQ] addr=%d, data_len=%d, CRC=OK -> sending to TCP\n", addr, data_len);
                    unsigned char tcp_resp[2048];
                    int resp_len = send_to_tcp_and_get_response(&rx_buf[i + 18], data_len, tcp_resp, sizeof(tcp_resp));
                    if (resp_len > 0)
                    {
                        log_hex("TCP RX", tcp_resp, resp_len);
                        unsigned char tx_buf[2048];
                        memset(tx_buf, 0, sizeof(tx_buf));
                        memcpy(tx_buf, &rx_buf[i], 16);
                        tx_buf[4] = 0x01;
                        tx_buf[5] = 0x03;
                        tx_buf[16] = (resp_len >> 8) & 0xFF;
                        tx_buf[17] = resp_len & 0xFF;
                        memcpy(&tx_buf[18], tcp_resp, resp_len);
                        unsigned short tx_crc = crc16(tx_buf, 18 + resp_len);
                        tx_buf[18 + resp_len] = (tx_crc >> 8) & 0xFF;
                        tx_buf[18 + resp_len + 1] = tx_crc & 0xFF;
                        write(com_fd, tx_buf, 18 + resp_len + 2);
                        log_hex("COM TX", tx_buf, 18 + resp_len + 2);
                        syslog(LOG_INFO, ">>> [MY TX RESP] sent %d bytes back to radio", resp_len);
                        printf(">>> [MY TX RESP] sent %d bytes back to radio\n", resp_len);
                    }
                    else
                    {
                        syslog(LOG_WARNING, ">>> [TCP TIMEOUT] No response from TCP for addr=%d", addr);
                        printf(">>> [TCP TIMEOUT] No response from TCP for addr=%d\n", addr);
                        if (tcp_fd >= 0)
                        {
                            close(tcp_fd);
                            tcp_fd = -1;
                        }
                    }
                    i += full_len;
                }
                if (i > 0 && i <= rx_len)
                {
                    memmove(rx_buf, rx_buf + i, rx_len - i);
                    rx_len -= i;
                }
                // Защита от переполнения буфера при сплошном шуме
                if (rx_len >= (int)sizeof(rx_buf) - 64)
                {
                    rx_len = 0;
                }
            }
        }
    }
    if (com_fd >= 0)
        close(com_fd);
    if (tcp_fd >= 0)
        close(tcp_fd);
    closelog();
    return 0;
}