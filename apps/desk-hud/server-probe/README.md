# Hermes Linux 探针

运行 `python3 probe.py`。默认监听 `127.0.0.1:18768`，可用 `HUD_PROBE_HOST`、`HUD_PROBE_PORT` 设置，命令行 `--host`、`--port` 优先。

`GET /healthz` 公开返回健康状态。`GET /` 和 `GET /metrics` 返回资源用量及服务状态。设置 `HUD_PROBE_TOKEN` 后，两者均要求 `Authorization: Bearer <token>`。Bridge 的 `server_url` 指向 HTTPS 指标地址，`server_token` 与探针一致。

`HUD_PROBE_DISK_PATH` 默认取根目录。`HUD_PROBE_SERVICES` 默认取 `Hermes=hermes-gateway,Caddy=caddy,Avatar=fatjiao-avatar`。目标支持 systemd 单元名、`proc:命令行子串` 或 `url:http://localhost:端口/路径`。HTTP 状态码低于 500 即视为可用。

Caddy 示例（替换域名并设置探针令牌）：

```caddyfile
hud.example.com {
    reverse_proxy 127.0.0.1:18768
}
```
