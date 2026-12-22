"""The creator of a notice is alerted, on their own devices only, when it is approved or rejected."""
import pytest
from fastapi.testclient import TestClient

import app.services.firebase_push_service as push
from app.auth_test_helpers import bearer
from app.db.database import SessionLocal
from app.main import app
from app.models.announcement import Announcement
from app.models.announcement_category import AnnouncementCategory
from app.models.push_device import PushDevice
from app.models.user import User

client = TestClient(app)
ADMIN = bearer("ESDev01")
TEACHER = "dbitaimlt022022"
TITLE = "Lab moved to Saturday"


def _user_id(username: str) -> int:
    with SessionLocal() as db:
        return db.query(User.id).filter(User.username == username).scalar()


def _pending_notice() -> int:
    with SessionLocal() as db:
        category_id = db.query(AnnouncementCategory.id).first()[0]
    res = client.post("/api/v1/announcements", headers=bearer(TEACHER), json={
        "title": TITLE, "description": "Friday's lab session moves to Saturday 10 AM.",
        "category_id": category_id, "target_audience": "AIML Department"})
    assert res.status_code in (200, 201), res.text
    return res.json()["id"]


def _moderate(action: str, notice_id: int, remarks: str | None = None):
    res = client.post(f"/api/v1/announcements/{notice_id}/{action}", headers=ADMIN, json={"remarks": remarks})
    assert res.status_code == 200, res.text


def _status(notice_id: int) -> str:
    with SessionLocal() as db:
        return str(db.get(Announcement, notice_id).status).upper()


@pytest.fixture
def alerts(monkeypatch):
    """Records the personal pushes instead of sending them."""
    sent = []
    monkeypatch.setattr(push.firebase_push_service, "send_user_push",
                        lambda db, user_id, title, body, data: sent.append((user_id, title, body, data)))
    return sent


def test_creator_is_alerted_once_on_approval(alerts):
    nid = _pending_notice()
    _moderate("approve", nid)
    assert alerts == [(_user_id(TEACHER), "Notice approved", TITLE,
                       {"type": "APPROVAL_RESULT", "announcement_id": str(nid), "status": "APPROVED"})]


def test_creator_is_alerted_once_on_rejection_with_the_reason(alerts):
    nid = _pending_notice()
    _moderate("reject", nid, "Wrong date")
    assert alerts == [(_user_id(TEACHER), "Notice rejected", f"{TITLE} — Reason: Wrong date",
                       {"type": "APPROVAL_RESULT", "announcement_id": str(nid), "status": "REJECTED"})]


@pytest.mark.parametrize("action", ["APPROVE", "REJECT"])
def test_batch_moderation_alerts_the_creator_of_each_notice(alerts, action):
    ids = [_pending_notice(), _pending_notice()]
    res = client.post("/api/v1/announcements/batch-moderate", headers=ADMIN, json={"action": action, "ids": ids})
    assert res.status_code == 200, res.text
    assert [(a[0], a[3]["announcement_id"]) for a in alerts] == [(_user_id(TEACHER), str(i)) for i in ids]


@pytest.mark.parametrize("action", ["approve", "reject"])
def test_no_alert_when_the_approver_is_the_creator(alerts, action):
    nid = _pending_notice()
    with SessionLocal() as db:
        db.get(Announcement, nid).created_by = _user_id("ESDev01")
        db.commit()
    _moderate(action, nid)
    assert alerts == []


@pytest.mark.parametrize("action,expected", [("approve", "PUBLISHED"), ("reject", "REJECTED")])
def test_moderation_succeeds_when_the_alert_fails(monkeypatch, action, expected):
    calls = []

    def boom(*args, **kwargs):
        calls.append(args)
        raise RuntimeError("push service down")

    monkeypatch.setattr(push.firebase_push_service, "send_user_push", boom)
    nid = _pending_notice()
    _moderate(action, nid)
    assert calls and expected in _status(nid)


def test_the_push_reaches_only_that_users_devices(monkeypatch):
    from firebase_admin import messaging

    sent = []

    def send_each_for_multicast(message, dry_run=False, app=None):
        sent.append(message)
        ok = type("R", (), {"success": True, "exception": None})()
        return type("B", (), {"responses": [ok] * len(message.tokens), "success_count": len(message.tokens)})()

    monkeypatch.setattr(push, "get_firebase_admin_app", lambda: object())
    monkeypatch.setattr(messaging, "send_each_for_multicast", send_each_for_multicast)
    with SessionLocal() as db:
        db.query(PushDevice).delete()
        db.commit()
    for user, token in ((TEACHER, "creator-token-abcdefghijklmnopqrstuvwxyz"),
                        ("1db23ci079", "other-token-abcdefghijklmnopqrstuvwxyz")):
        res = client.post("/api/v1/push/register", headers=bearer(user), json={"token": token, "platform": "web"})
        assert res.status_code == 200, res.text

    nid = _pending_notice()
    sent.clear()
    with SessionLocal() as db:
        result = push.firebase_push_service.send_user_push(
            db, _user_id(TEACHER), "Notice approved", TITLE,
            {"type": "APPROVAL_RESULT", "announcement_id": nid, "status": "APPROVED"})
    assert result["status"] == "sent"
    [message] = sent
    assert message.tokens == ["creator-token-abcdefghijklmnopqrstuvwxyz"]
    assert message.android.priority == "high" and message.android.notification.sound == "default"
    assert message.webpush.fcm_options.link.endswith(f"/announcement?id={nid}")
    assert message.data["announcement_id"] == str(nid)
