# Radiobridge

Прозрачный мост между радиостанцией (COM-порт) и TCP-сервером (RS-485).

## Установка на роутер

1. Подключитесь к роутеру по SSH.
2. Добавьте репозиторий в список источников пакетов:
   ```bash
   echo "src/gz radiobridge https://github.com/kip0x00/radiobridge/releases/download/latest" >> /etc/opkg/customfeeds.conf

3. Обновите список пакетов:

    ```bash
    opkg update

4. Установите пакет:

    ```bash
    opkg install radiobridge

5. Включите и запустите сервис:

    ```bash
    /etc/init.d/radiobridge enable
    /etc/init.d/radiobridge start

## Обновление
Для обновления до последней версии достаточно выполнить:

    ```bash
    opkg update
    opkg upgrade radiobridge