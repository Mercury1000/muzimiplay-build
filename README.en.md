# MuzimiPlay Run

> **Docker images for quick server deployment, plus the Windows client installer**

This repository is the **release repository** of [MuzimiPlay](https://gitee.com/Mercury1000/cpp_microservice_videoplayer):
one `docker compose up` brings up every backend microservice, and one exe installs the Windows client.

| Content | Path |
|---|---|
| Server orchestration | `docker-compose.yml` |
| Server runtime config | `global.conf` |
| Database schema | `sql.d/data.sql` |
| Client installer | `client/MuzimiPlay-Setup-1.0.0.exe` |
| Installer source & build scripts | `client/installer/` |

---

## 1. Server deployment

All five services share one image; the `EXEC_FILE` environment variable decides which process runs.

| Service | Container | Port | Role |
|---|---|---|---|
| gateway | gateway_service | 10000 | Unified HTTP entry, auth & forwarding |
| file | file_service | 10001 | File upload/download (FastDFS) |
| user | user_service | 10002 | Login, sessions, follows |
| video | video_service | 10003 | Videos, danmaku, likes, review |
| transcode | transcode_service | — | Consumes MQ queue, async transcoding |

### 1.1 Prepare the middleware

`docker-compose.yml` references two **external networks**; the middleware must already be reachable
on the same Docker network (hostnames come from `global.conf`):

| Component | Hostname | Default port |
|---|---|---|
| MySQL | `dev-mysql` | 3306 |
| Redis | `dev-redis` | 6379 |
| RabbitMQ | `dev-rabbitmq` | 5672 |
| Elasticsearch | `dev-elasticsearch` | 9200 |
| etcd (service discovery) | `dev-etcd` | 2379 |
| FastDFS tracker | `dev-tracker` | 22122 |

Create the networks if they do not exist yet:

```bash
docker network create dev-environment_dev-network
docker network create dev-environment_fdfs-net
```

### 1.2 Initialize the database

```bash
docker exec -i dev-mysql mysql -uroot -p123456 < sql.d/data.sql
```

The script creates the `vptest` database, all tables, and the initial roles/permissions.

### 1.3 Start the services

```bash
docker compose pull
docker compose up -d
docker compose ps
```

A passing gateway health check means the stack is up:

```bash
curl http://127.0.0.1:10000/
```

### 1.4 Adjust configuration

`global.conf` is mounted into the containers at `/conf/global.conf`; restart after editing:

```bash
docker compose restart
```

> ⚠️ **Security note**: database passwords, RabbitMQ credentials and the email app password in
> `global.conf` are stored in plain text. Replace them with your own before exposing the stack,
> and avoid publishing this file.

---

## 2. Client installation

### 2.1 Download

Grab [`client/MuzimiPlay-Setup-1.0.0.exe`](client/MuzimiPlay-Setup-1.0.0.exe) (about 74 MB; Qt runtime,
libmpv and ffmpeg are bundled, no extra environment needed).

### 2.2 Install

Run the installer and follow the wizard:

- Default location `%LOCALAPPDATA%\MuzimiPlay`, **no administrator rights required**
- Desktop and Start Menu shortcuts are created automatically
- Tick "Launch MuzimiPlay after install" to start right away

Silent install for unattended deployment:

```bat
MuzimiPlay-Setup-1.0.0.exe /S /D=D:\MuzimiPlay
```

### 2.3 Point the client at your server

`config.ini` in the installation directory:

```ini
[server]
ip=127.0.0.1
port=10000
```

Keep the defaults when the server runs in Docker on the same machine; otherwise set `ip` to that machine's address.

### 2.4 Uninstall

Any of:

- Start Menu → MuzimiPlay → **卸载 MuzimiPlay**
- Control Panel → Programs and Features → MuzimiPlay
- Run `uninstall.exe` from the installation directory

Uninstalling removes the program directory, shortcuts and the registry entry. Local data under
`%APPDATA%\MuzimiPlay` (login session, playback progress) is kept so a reinstall continues where you left off.

---

## 3. Rebuilding the installer

Sources live in [`client/installer/`](client/installer/); two steps produce the installer.

### 3.1 Build the runtime directory

```bash
cd client/installer
./package-runtime.sh <client source dir> <output runtime dir>
```

Release build → `windeployqt` collects Qt dependencies → `ffmpeg.exe` and `libmpv-2.dll` are added.

### 3.2 Build the installer

```bash
./build-installer.sh <runtime dir> <output installer>
```

`windres` compiles resources → `g++` builds the installer stub → Python compresses the runtime directory
→ everything is concatenated into a single exe.

### Installer layout

```
[installer stub][compressed payload][footer, 20 bytes]
                                     ├─ "MZPE"
                                     ├─ payloadSize
                                     └─ stubSize
```

- Every file in the payload is raw-deflated individually, falling back to store when compression does not help
- Files are inflated in memory and written straight to the target directory — no temp files, no external commands
- The uninstaller is a copy of the stub without the payload; double-clicking `uninstall.exe` uninstalls

Requirements: Qt 6.5+ (with MinGW and windeployqt), Python 3.

---

## 4. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| `docker compose up` cannot find the network | Run the two `docker network create` commands above |
| Services keep restarting | Middleware not ready or `global.conf` addresses/credentials mismatch — check `docker compose logs` |
| Client cannot reach the server | Check `ip`/`port` in `config.ini` and that port `10000` is reachable |
| Uploaded video stuck in transcoding | Verify `dev-tracker` is reachable and the RabbitMQ queues are healthy |
| "Cannot write file" during install | MuzimiPlay is running — close it and install again |
