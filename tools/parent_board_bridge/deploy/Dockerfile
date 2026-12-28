# 家长留言板中转服务（仅 Python 标准库，无需 pip 安装）
# 构建上下文为上一级目录（tools/parent_board_bridge），见 docker-compose.yml
FROM python:3.12-slim

RUN useradd --system --uid 1000 --create-home bridge
WORKDIR /app
COPY parent_board_bridge.py /app/parent_board_bridge.py

USER bridge
EXPOSE 8787
VOLUME ["/data"]

# 健康检查：/healthz 返回 200 {"ok":true}
HEALTHCHECK --interval=30s --timeout=6s --start-period=10s --retries=3 \
  CMD ["python3", "-c", "import urllib.request; urllib.request.urlopen('http://127.0.0.1:8787/healthz', timeout=4)"]

ENTRYPOINT ["python3", "/app/parent_board_bridge.py"]
