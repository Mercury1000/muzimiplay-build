# MuzimiPlay 部署仓库

> **播放器服务端快速部署 docker 容器镜像与客户端安装程序**

本仓库是 [MuzimiPlay](https://gitee.com/Mercury1000/cpp_microservice_videoplayer) 的**发布仓库**：
一条 `docker compose up` 拉起全部服务端微服务，一个 exe 装好 Windows 客户端。

| 内容 | 位置 |
|---|---|
| 服务端镜像编排 | `docker-compose.yml` |
| 服务端运行配置 | `global.conf` |
| 数据库初始化脚本 | `sql.d/data.sql` |
| 客户端安装程序 | `client/MuzimiPlay-Setup-1.0.0.exe` |
| 安装程序源码与构建脚本 | `client/installer/` |

---

## 一、服务端部署

五个微服务共用同一个镜像，按 `EXEC_FILE` 环境变量启动不同进程：

| 服务 | 容器 | 端口 | 职责 |
|---|---|---|---|
| gateway | gateway_service | 10000 | 统一 HTTP 入口，权限校验与转发 |
| file | file_service | 10001 | 文件上传下载（FastDFS） |
| user | user_service | 10002 | 登录注册、会话、关注 |
| video | video_service | 10003 | 视频、弹幕、点赞、审核 |
| transcode | transcode_service | — | 消费 MQ 队列，异步转码 |

### 1. 准备依赖中间件

`docker-compose.yml` 引用了两个**外部网络**，依赖中间件需先在同一 Docker 网络内就位
（主机名来自 `global.conf`）：

| 组件 | 主机名 | 默认端口 |
|---|---|---|
| MySQL | `dev-mysql` | 3306 |
| Redis | `dev-redis` | 6379 |
| RabbitMQ | `dev-rabbitmq` | 5672 |
| Elasticsearch | `dev-elasticsearch` | 9200 |
| etcd（服务发现） | `dev-etcd` | 2379 |
| FastDFS tracker | `dev-tracker` | 22122 |

没有现成环境时，先建网络再把中间件接进去：

```bash
docker network create dev-environment_dev-network
docker network create dev-environment_fdfs-net
```

### 2. 初始化数据库

```bash
docker exec -i dev-mysql mysql -uroot -p123456 < sql.d/data.sql
```

脚本会创建 `vptest` 库与全部表，并写入初始角色与权限数据。

### 3. 启动服务

```bash
docker compose pull
docker compose up -d
docker compose ps
```

网关健康检查通过即表示启动成功：

```bash
curl http://127.0.0.1:10000/
```

### 4. 按需修改配置

`global.conf` 挂载到容器内 `/conf/global.conf`，改完重启即可：

```bash
docker compose restart
```

> ⚠️ **安全提醒**：`global.conf` 中数据库口令、RabbitMQ 口令、邮箱授权码均为明文。
> 部署到公网前请务必改成自己的凭据，并避免将该文件公开传播。

---

## 二、客户端安装

### 1. 下载安装程序

下载 [`client/MuzimiPlay-Setup-1.0.0.exe`](client/MuzimiPlay-Setup-1.0.0.exe)（约 74 MB，已含 Qt 运行库、libmpv、ffmpeg，无需另装环境）。

### 2. 安装

双击运行，按向导操作：

- 默认安装到 `%LOCALAPPDATA%\MuzimiPlay`，**不需要管理员权限**
- 自动创建桌面快捷方式与开始菜单项
- 勾选「安装完成后启动 MuzimiPlay」可直接运行

命令行静默安装（用于批量部署）：

```bat
MuzimiPlay-Setup-1.0.0.exe /S /D=D:\MuzimiPlay
```

### 3. 配置服务器地址

安装目录下的 `config.ini`：

```ini
[server]
ip=127.0.0.1
port=10000
```

服务端在本机 docker 时保持默认即可；部署在其他机器时把 `ip` 改成那台机器的 IP。

### 4. 卸载

三种方式任选：

- 开始菜单 → MuzimiPlay → **卸载 MuzimiPlay**
- 控制面板 → 程序和功能 → MuzimiPlay
- 运行安装目录下的 `uninstall.exe`

卸载会删除程序目录、快捷方式与注册表卸载项；`%APPDATA%\MuzimiPlay` 下的本地数据
（登录会话、播放进度）会保留，重新安装后仍可继续使用。

---

## 三、重新构建客户端安装包

源码位于 [`client/installer/`](client/installer/)，两步生成安装程序。

### 1. 生成运行目录

```bash
cd client/installer
./package-runtime.sh <客户端源码目录> <输出运行目录>
```

依次完成：Release 编译 → `windeployqt` 收集 Qt 依赖 → 补齐 `ffmpeg.exe` 与 `libmpv-2.dll`。

### 2. 打成安装程序

```bash
./build-installer.sh <运行目录> <输出安装程序>
```

依次完成：`windres` 编译资源 → `g++` 编译安装器 → Python 压缩运行目录 → 拼接成单个 exe。

### 安装程序结构

```
[安装器 stub][压缩 payload][footer 20 字节]
                              ├─ "MZPE"
                              ├─ payloadSize
                              └─ stubSize
```

- payload 内每个文件独立 raw deflate 压缩，压缩后不比原文件小则退回 store
- 安装时在内存中解压写入目标目录，不落临时文件、不依赖外部命令
- 卸载器 = 安装器 stub 的副本（不含 payload），`uninstall.exe` 双击即卸载

环境要求：Qt 6.5+（含 MinGW 与 windeployqt）、Python 3。

---

## 四、常见问题

| 现象 | 原因与处理 |
|---|---|
| `docker compose up` 报找不到网络 | 先执行上面的 `docker network create` 两条命令 |
| 服务反复重启 | 中间件未就绪或 `global.conf` 中的地址/口令不匹配，看 `docker compose logs` |
| 客户端连不上服务端 | 检查 `config.ini` 的 ip/port，以及服务端 `10000` 端口是否放行 |
| 视频上传后一直转码中 | 检查 `dev-tracker` 是否可达、RabbitMQ 队列是否正常 |
| 安装时报「无法写入文件」 | MuzimiPlay 正在运行，先关闭再安装 |
