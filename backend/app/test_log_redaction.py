"""Sign-in tokens must not reach the server logs, checked against a real uvicorn server."""
import asyncio
import logging
import socket
import threading
import time

import uvicorn
import websockets
from fastapi import FastAPI, WebSocket

from app.core.log_redaction import install_log_redaction, redact

SECRET = "eyJhbGciOiJIUzI1NiJ9.payload.signature"


def test_only_the_secret_value_is_hidden():
    assert redact(f"/api/v1/ws/live?token={SECRET}&v=2") == "/api/v1/ws/live?token=[hidden]&v=2"
    assert redact("/api/v1/announcements/?status=Published") == "/api/v1/announcements/?status=Published"
    assert redact(200) == 200


def test_uvicorn_hides_the_token_but_the_socket_still_gets_it():
    received = []
    probe = FastAPI()

    @probe.websocket("/ws/live")
    async def live(ws: WebSocket):
        received.append(ws.query_params["token"])
        await ws.accept()
        await ws.send_text("ok")
        await ws.close()

    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    server = uvicorn.Server(uvicorn.Config(probe, host="127.0.0.1", port=port))
    install_log_redaction()  # after uvicorn set up its loggers, as when it imports app.main

    lines = []

    class Collect(logging.Handler):
        def emit(self, record):
            lines.append(record.getMessage())

    collector = Collect()
    loggers = [logging.getLogger(n) for n in ("uvicorn.error", "uvicorn.access")]
    for lg in loggers:
        lg.addHandler(collector)
    thread = threading.Thread(target=server.run, daemon=True)
    thread.start()
    try:
        deadline = time.time() + 10
        while not server.started and time.time() < deadline:
            time.sleep(0.05)

        async def connect():
            async with websockets.connect(f"ws://127.0.0.1:{port}/ws/live?token={SECRET}", proxy=None) as ws:
                assert await ws.recv() == "ok"

        asyncio.run(connect())
    finally:
        server.should_exit = True
        thread.join(10)
        for lg in loggers:
            lg.removeHandler(collector)

    assert received == [SECRET]
    logged = [line for line in lines if "/ws/live" in line]
    assert logged and all("token=[hidden]" in line for line in logged)
    assert not any(SECRET in line for line in lines)
