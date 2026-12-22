"""Keeps sign-in tokens out of the server logs.

The live-update socket takes its access token as ?token= in the address, because browsers cannot
send headers with a WebSocket, and uvicorn logs the full address of every connection.
"""

import logging
import re

_SECRET_PARAM = re.compile(r"([?&](?:access_token|refresh_token|device_key|token|key)=)[^&\s\"']+", re.IGNORECASE)

UVICORN_LOGGERS = ("uvicorn.error", "uvicorn.access")


def redact(value):
    return _SECRET_PARAM.sub(r"\1[hidden]", value) if isinstance(value, str) else value


class RedactSecretsFilter(logging.Filter):
    """Replaces secret query values in a log record; never drops the record."""

    def filter(self, record: logging.LogRecord) -> bool:
        record.msg = redact(record.msg)
        if isinstance(record.args, tuple):
            record.args = tuple(redact(arg) for arg in record.args)
        return True


def install_log_redaction() -> None:
    for name in UVICORN_LOGGERS:
        target = logging.getLogger(name)
        if not any(isinstance(f, RedactSecretsFilter) for f in target.filters):
            target.addFilter(RedactSecretsFilter())
