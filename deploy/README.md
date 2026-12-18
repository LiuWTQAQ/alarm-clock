# 部署到宝塔（腾讯云轻量 · OpenCloudOS 9.4 · nginx 1.28）

现有环境：宝塔面板 + nginx 1.28 + MariaDB + PHP（WordPress 在 80/443），Python 3.11.6。
本项目的原则：**不碰 WordPress 的站点配置、不共用端口、不共用数据库**。

## 一、DNS

腾讯云 DNSPod 添加记录：

| 主机记录 | 类型 | 值 |
|---|---|---|
| `alarm` | A | `119.91.35.90` |

子域名沿用主域名备案，无需重新备案。

## 二、宝塔建站（只做一次）

1. **网站 → 添加站点**：域名 `alarm.yoshino-liuwt.top`，PHP 版本选“纯静态”，不创建数据库。
2. **站点设置 → SSL**：Let's Encrypt 申请证书，开启“强制 HTTPS”。
3. **站点设置 → 反向代理 → 添加反向代理**：
   - 代理名称：`alarm-api`
   - 目标 URL：`http://127.0.0.1:8001`
   - 发送域名：`$host`
4. 宝塔会自动在 `/www/server/panel/vhost/nginx/alarm.yoshino-liuwt.top.conf` 里生成 `location /` 反代，**不要手改 WordPress 的 conf**。

## 三、后端服务（SSH）

从仓库根目录运行下列命令。项目数据由 FastAPI 存入独立 SQLite 数据库，路径由 `ALARM_DB` 指定。

```bash
# 独立用户与目录
useradd -r -s /sbin/nologin alarm 2>/dev/null || true
mkdir -p /opt/alarm/{releases,data}
chown -R alarm:alarm /opt/alarm

# 虚拟环境（系统自带 Python 3.11）
python3 -m venv /opt/alarm/venv
/opt/alarm/venv/bin/pip install -q --upgrade pip
/opt/alarm/venv/bin/pip install -r server/requirements.txt

# 先创建仅 root 可读的 /etc/alarm.env，填入 ALARM_PASS 和 MQTT_URL，详见第七节。
# systemd
cp deploy/alarm.service /etc/systemd/system/alarm.service
systemctl daemon-reload
systemctl enable --now alarm
systemctl status alarm --no-pager
```

## 四、首次发布

```bash
cd ~/alarm-clock        # 或 /root/alarm-clock
./deploy/deploy.sh
curl -s http://127.0.0.1:8001/api/devices
```

## 五、验证

```bash
curl -I https://alarm.yoshino-liuwt.top            # 200 + 证书正常
curl -s https://alarm.yoshino-liuwt.top/api/devices
```

浏览器打开 `https://alarm.yoshino-liuwt.top` 应看到 H5 控制页。

## 六、以后每次更新

```bash
cd ~/alarm-clock && git pull && ./deploy/deploy.sh
```

## 七、端口

| 端口 | 用途 | 公网 |
|---|---|---|
| 80 / 443 | 宝塔 nginx | 已开 |
| 8001 | FastAPI | 否（127.0.0.1） |
| 1883 | 同机 FastAPI 连接 Mosquitto | 仅回环接口 |
| 8883 | 设备通过 TLS 连接 Mosquitto | 按需限制来源 |

服务从权限为 0600 的 /etc/alarm.env 读取 ALARM_PASS（至少 12 个字符）和 MQTT_URL。首次启用前设置新的独立密码。修改密码并重启后，该账号旧会话会失效。ALARM_USER 指定登录账号。模拟器通过环境变量读取相同的登录设置，生产模式关闭模拟器接口。

先备份现有 broker 配置和账号文件。安装脚本会替换这两个文件。设置 MQ_USER、MQ_PASS、MQ_CERT（完整证书链路径）和 MQ_KEY（私钥路径），确保 mosquitto 用户有读取权限。关闭公网 1883。后端同机连接使用 mqtt://用户名:密码@127.0.0.1:1883，异机连接使用 mqtts://用户名:密码@域名:8883。用户名和密码中的 URL 保留字符须百分号编码。

固件使用 ISRG Root X1 作为信任锚，MQTT_HOST 应与证书域名一致。先更新后端和 broker，再接入设备。若 TLS 或校时失败，设备保持本地运行并重试。固件与服务端的版本同步需要两端同时升级。
