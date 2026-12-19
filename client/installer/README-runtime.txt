MuzimiPlay 客户端运行包
=======================

启动方式
    双击 MuzimiPlay.exe

服务器地址配置
    用记事本打开 config.ini，修改为你的服务端地址：

        [server]
        ip=127.0.0.1
        port=10000

    - 服务端用本仓库的 docker-compose 启动时，默认就是 127.0.0.1:10000
    - 服务端部署在其他机器时，把 ip 改成那台机器的 IP

目录说明
    MuzimiPlay.exe      主程序
    ffmpeg/ffmpeg.exe   视频处理（转码/首帧截图）依赖
    libmpv-2.dll        播放内核
    config.ini          服务器地址配置
    其余为 Qt 运行库

本地数据
    登录会话、播放进度等保存在：
    %APPDATA%\MuzimiPlay\MuzimiPlay.json
