"""Local presentation display for the AZSensorSuite BLE client."""

from __future__ import annotations

import asyncio
import contextlib
import json
import time
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from .azss_client import AzssSession

COUNT_UUID = "229a0002-ad33-4a06-9bce-c34201743655"
CLOCK_UUID = "229a0006-ad33-4a06-9bce-c34201743655"
SCHEDULE_HOURS = {0x30: (8, 16), 0x31: (8, 18), 0x32: (9, 21), 0x33: (0, 24)}
AMBIENT_REFRESH_S = 180
ACTIVE_WINDOW_S = 10


class DemoDisplay:
    def __init__(self, session: AzssSession) -> None:
        self.session = session
        self.server: asyncio.Server | None = None
        self.tasks: list[asyncio.Task] = []
        self.count = 0
        self.last_detection: float | None = None
        self.ambient: tuple[int, int] | None = None
        self.ambient_read_at: float | None = None
        self.ambient_stale = False
        self.poll = False
        self.listening = False
        self.download_active = False
        self.baseline: int | None = None
        self.status = ""
        self.schedules: dict[str, tuple[int, int]] = {}
        self.weekends_disabled: dict[str, bool] = {}
        self.clock: tuple[int, float] | None = None

    async def start(self, *, poll: bool = False) -> str:
        if self.server is None:
            self.server = await asyncio.start_server(self.serve, "127.0.0.1", 0)
        if not self.tasks or self.poll != poll:
            await self.stop_receiving()
            self.poll = poll
            self.tasks = [
                asyncio.create_task(self.receive()),
                asyncio.create_task(self.refresh_ambient()),
            ]
        port = self.server.sockets[0].getsockname()[1]
        return f"http://127.0.0.1:{port}/"

    async def stop_receiving(self) -> None:
        for task in self.tasks:
            task.cancel()
        await asyncio.gather(*self.tasks, return_exceptions=True)
        self.tasks.clear()
        try:
            await self.session.unwatch_count("demo")
        finally:
            self.listening = False
            self.baseline = None
            self.status = ""

    async def stop(self) -> None:
        if self.server is None:
            return
        self.server.close()
        await self.server.wait_closed()
        self.server = None
        await self.stop_receiving()

    def reset(self) -> None:
        self.count = 0
        self.last_detection = None

    def connection_lost(self) -> None:
        self.listening = False
        self.baseline = None
        self.last_detection = None
        self.ambient_stale = True
        self.clock = None
        self.status = ""

    def set_download_active(self, active: bool) -> None:
        self.download_active = active
        self.baseline = None

    def command_succeeded(self, command: int) -> None:
        address = self.session.address
        if address is None:
            return
        if command in SCHEDULE_HOURS:
            self.schedules[address] = SCHEDULE_HOURS[command]
        elif command in (0x34, 0x35):
            self.weekends_disabled[address] = command == 0x34

    def update_clock(self, milliseconds: int) -> None:
        self.clock = milliseconds, time.monotonic()

    def record_detection(self, passes: int = 1) -> None:
        self.count += passes
        self.last_detection = time.monotonic()

    def update_ambient(self, temperature: int, humidity: int) -> None:
        self.ambient = temperature, humidity
        self.ambient_read_at = time.time()
        self.ambient_stale = False

    async def receive(self) -> None:
        while True:
            started_at = time.monotonic()
            delay = 0.5
            if not self.session.is_connected:
                self.connection_lost()
            elif self.poll and self.download_active:
                self.status = "Polling paused during download"
                self.baseline = None
            else:
                try:
                    if self.poll:
                        raw = await asyncio.wait_for(self.session.read_char(COUNT_UUID), 5)
                        if len(raw) != 4:
                            raise ValueError("Invalid Count value")
                        if not self.download_active:
                            count = int.from_bytes(raw, "little")
                            if self.baseline is not None and count > self.baseline:
                                self.record_detection(count - self.baseline)
                            self.baseline = count
                    elif not self.listening:
                        await self.session.watch_count(lambda _: self.record_detection(), "demo")
                        self.listening = True
                    self.status = "Polling fallback · 2 Hz" if self.poll else ""
                except Exception:
                    self.status = "Waiting for Count"
                    self.baseline = None
                    delay = 2
            await asyncio.sleep(max(0, delay - (time.monotonic() - started_at)))

    async def refresh_ambient(self) -> None:
        address = None
        next_read = 0.0
        while True:
            connected_address = self.session.address if self.session.is_connected else None
            if connected_address is None:
                address = None
            elif connected_address != address or time.monotonic() >= next_read:
                address = connected_address
                next_read = time.monotonic() + AMBIENT_REFRESH_S
                try:
                    reading = await asyncio.wait_for(self.session.read_ambient(), 10)
                    if self.session.is_connected and self.session.address == address:
                        self.update_ambient(*reading)
                except Exception:
                    self.ambient_stale = True
                try:
                    raw = await asyncio.wait_for(self.session.read_char(CLOCK_UUID), 5)
                    if self.session.is_connected and self.session.address == address and len(raw) == 8:
                        self.update_clock(int.from_bytes(raw, "little", signed=True))
                except Exception:
                    self.clock = None
            await asyncio.sleep(0.5)

    def snapshot(self) -> dict:
        now = time.monotonic()
        age = now - self.last_detection if self.last_detection is not None else float("inf")
        connected = self.session.is_connected
        address = self.session.address
        sleeping = False
        if self.clock is not None:
            clock, clock_read_at = self.clock
            device_seconds = clock // 1000 + int(now - clock_read_at)
            device_hour = device_seconds % 86400 // 3600
            weekday = (device_seconds // 86400 + 3) % 7
            start, end = self.schedules.get(address, (0, 24))
            sleeping = not start <= device_hour < end
            sleeping |= self.weekends_disabled.get(address, False) and weekday >= 5

        if not connected:
            state = "disconnected"
        elif sleeping:
            state = "sleep"
        elif age < ACTIVE_WINDOW_S:
            state = "active"
        else:
            state = "idle"
        return {
            "count": self.count,
            "state": state,
            "link": self.status or ("Connecting to Count" if connected and not self.listening else ""),
            "ambient": self.ambient,
            "ambient_read_at": self.ambient_read_at,
            "ambient_stale": self.ambient_stale or not connected,
        }

    async def serve(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        try:
            request = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), 3)
            request_line = request.split(b"\r\n", 1)[0].split()
            if request_line[:2] == [b"GET", b"/"]:
                body = Path(__file__).with_name("azss_demo.html").read_bytes()
                status, content_type = "200 OK", "text/html; charset=utf-8"
            elif request_line[:2] == [b"GET", b"/state"]:
                body = json.dumps(self.snapshot()).encode()
                status, content_type = "200 OK", "application/json"
            else:
                body = b"Not found"
                status, content_type = "404 Not Found", "text/plain"
            headers = (
                f"HTTP/1.1 {status}\r\nContent-Type: {content_type}\r\n"
                f"Content-Length: {len(body)}\r\nCache-Control: no-store\r\n"
                "Connection: close\r\n\r\n"
            )
            writer.write(headers.encode() + body)
            await writer.drain()
        except (OSError, EOFError, asyncio.LimitOverrunError, asyncio.TimeoutError):
            pass
        finally:
            writer.close()
            with contextlib.suppress(OSError):
                await writer.wait_closed()
