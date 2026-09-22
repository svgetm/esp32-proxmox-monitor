# Подключение GETLAB к Proxmox VE

1. Создайте в Proxmox API-токен с правами чтения состояния узла, VM и CT (например, `PVEAuditor`).
2. Скопируйте `src/config/app_config.example.h` в `src/config/app_config.h` и заполните `PROXMOX_HOST`, `PROXMOX_NODE`, `PROXMOX_TOKEN_ID` и `PROXMOX_TOKEN_SECRET`. В `PROXMOX_HOST` указывайте только IP-адрес или имя хоста, без `https://` и порта. Wi-Fi настраивается отдельно в `src/wifi_credentials.h` по примеру `src/wifi_credentials.example.h`.
3. Для разработки оставьте `PROXMOX_TLS_VERIFY 0`. Подключение останется HTTPS, но подлинность сервера и имя в сертификате проверяться не будут. `PROXMOX_CA_PEM` и `PROXMOX_CERT_NAME` можно оставить пустыми. При запуске появится предупреждение `Proxmox TLS certificate verification is DISABLED`.

Для включения проверки позже задайте `PROXMOX_TLS_VERIFY 1` и заполните `PROXMOX_CA_PEM` доверенным сертификатом CA. Для стандартного сертификата Proxmox используйте публичный `/etc/pve/pve-root-ca.pem`. Содержимое PEM запишите как C-строку с `\n` между строками. Если подключение идёт по IP, а сертификат выдан на DNS-имя, укажите это имя в `PROXMOX_CERT_NAME`. Для проверки срока действия сертификата нужен NTP; `APP_NTP_SERVER` можно направить на локальный сервер времени. Ключи `.key` в прошивку не копируйте.

Проверка после самостоятельной загрузки:

```powershell
pio device list
$port = Read-Host "Порт платы (например, COM7)"
pio run -t upload --upload-port $port
pio device monitor --port $port --baud 115200 --dtr 1 --rts 0
```

В логе ожидается `wifi: Connected; IP: ...`, затем `app: Proxmox update: ...`. `HTTP 401` указывает на проблему с токеном, `HTTP 403` — с правами. Для сетевого графика дополнительно логируются статус RRD-запроса и число разобранных выборок.

Шесть страниц: адрес и имя узла Proxmox, CPU и RAM вместе, диск, VM/CT, текущие RX/TX с графиком и состояние ESP. Сетевые данные берутся из `/nodes/{node}/rrddata?timeframe=hour&cf=AVERAGE`; при отсутствии числовой выборки отображается `N/A` или `NO HISTORY`. Горизонтальный свайп листает страницы: влево — следующая, вправо — предыдущая. Вертикальный свайп меняет яркость: вверх — ярче, вниз — темнее; шаг 10%, диапазон 10–100%, после перезагрузки снова 50%. Двойное касание выключает экран и подсветку, одно касание будит экран. Wi‑Fi и обновление Proxmox при этом продолжают работать.
