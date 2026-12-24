"""只交换临时标准存储目标和核对清单，不复制活动数据库或安装目录。"""
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
from tempfile import TemporaryDirectory
import uuid


def invoke(*args, error=None):
    cmd = [cli, "--data-dir", profile, "--json", *map(str, args)]
    result = subprocess.run(cmd, capture_output=True, timeout=30)
    reply = json.loads(result.stdout)
    assert reply["schema_version"] == 1
    if error:
        assert result.returncode == 11 and reply["error"]["code"] == error, reply
        return
    assert result.returncode == 0 and reply["ok"], reply
    return reply["data"]


def connect():
    invoke("remote", "add", "--name", "exchange", "--kind", "local", "--url", target, "--yes")


def prepare():
    target.mkdir()
    connect()
    games = {}
    # 两个同名作品使用不同 UUID。第一部有两个版本，第二部不能因同名被绑定。
    for index, names in enumerate([["原版", "日本語版"], ["限定版"]]):
        for name in names:
            path = root / f"sender-{index}-{name}.exe"
            path.write_bytes(b"fixture")
            if name == names[0]:
                game = invoke("game", "add", "--title", "星空の記憶", "--edition", name, "--executable", path)
                game_id = game["id"]
                games[game_id] = {}
            else:
                game = invoke("game", "install", "--id", game_id, "--edition", name, "--executable", path)
            edition = next(e for e in game["editions"] if e["name"] == name)
            games[game_id][edition["id"]] = name
            item = edition["installations"][0]
            if name == "原版":
                # 无需启动游戏。仅在隔离的发送端建立一个已结束的计时样本。
                sid = str(uuid.uuid4())
                with sqlite3.connect(profile / "atri.db") as db:
                    assert db.execute("PRAGMA user_version").fetchone() == (versions["database_schema_version"],)
                    db.execute("""INSERT INTO sessions(id,installation_id,edition_id,device_id,
                        started_at,checked_at,elapsed_ms,state) VALUES(?,?,?,?,
                        '2026-06-08T13:23:15.000Z','2026-06-08T13:24:30.000Z',75000,'completed')""",
                               (sid, item["id"], edition["id"], item["device_id"]))
                db.close()
                session = invoke("session", "update", "--id", sid, "--if-revision", 1, "--seconds", 71)
                session["installation_id"] = None
                rule = root / "rule.json"
                rule.write_text('{"schema_version":1,"roots":[{"id":"slot","kind":"file","base":"game","path":"progress.sav"}]}', encoding="utf-8")
                (root / "progress.sav").write_bytes(b"route A\x00")
                invoke("rule", "import", "--installation", item["id"], "--file", rule, "--if-revision", 1, "--yes")
                snapshot = invoke("save", "backup", "--installation", item["id"])
            select = ["--remote-game", "new"] if name == "限定版" else []
            invoke("sync", "run", "--remote", "exchange", "--installation", item["id"], *select, "--yes")
    return {"versions": versions, "games": games, "session": session, "snapshot": snapshot["id"]}


def receive(sample):
    assert sample["versions"] == versions
    connect()
    for gid in sample["games"]:
        invoke("sync", "import", "--remote", "exchange", "--remote-game", gid, "--yes")
    games = invoke("game", "list", "--sort", "play_seconds")
    assert len(games) == 2 and sorted(g["play_seconds"] for g in games) == [0, 71]
    for game in games:
        assert game["title"] == "星空の記憶"
        assert {e["id"]: e["name"] for e in game["editions"]} == sample["games"][game["id"]]
        assert all(not e["installations"] for e in game["editions"])
    session, = invoke("session", "list")
    assert session == sample["session"] and session["seconds"] == 71 and session["revision"] == 2
    path = root / "receiver.exe"
    path.write_bytes(b"receiver")
    game = invoke("game", "install", "--id", session["game_id"], "--edition", "原版", "--executable", path)
    item, = next(e["installations"] for e in game["editions"] if e["id"] == session["edition_id"])
    # Windows 临时目录可能使用短路径，登记时会展开为规范路径。
    assert path.samefile(item["executable"])
    assert item["device_id"] != session["device_id"]
    invoke("sync", "download", "--remote", "exchange", "--installation", item["id"],
           "--remote-edition", session["edition_id"], "--id", sample["snapshot"], "--yes")
    invoke("save", "export", "--id", sample["snapshot"], "--directory", root / "export")
    assert (root / "export/slot/file").read_bytes() == b"route A\x00"
    assert not (root / "progress.sav").exists()
    # 接收端修正秒数并回传，由另一份全新档案回读修订。
    invoke("session", "update", "--id", session["id"], "--if-revision", 2, "--seconds", 68)
    invoke("sync", "run", "--remote", "exchange", "--installation", item["id"], "--yes")
    return item["id"]


def reject_future(installation, snapshot):
    marker, = target.glob("a6-v2-root-*")
    marker.rename(target / marker.name.replace("v2", "v3"))
    before = {f.name: f.read_bytes() for f in target.iterdir()}
    invoke("sync", "run", "--remote", "exchange", "--installation", installation, "--yes",
           error="UNSUPPORTED_SYNC_PROTOCOL")
    assert before == {f.name: f.read_bytes() for f in target.iterdir()}
    database = profile / "atri.db"
    with sqlite3.connect(database) as db:
        db.execute("UPDATE snapshots SET manifest=json_set(manifest,'$.schema_version',999)")
        before = db.execute("SELECT * FROM snapshots").fetchall()
    db.close()
    # 失败会写入审计记录，仅核对原快照及其修订。
    invoke("save", "update", "--id", snapshot, "--name", "unexpected", "--if-revision", 1, error="INVALID_SNAPSHOT")
    with sqlite3.connect(database) as db:
        assert db.execute("SELECT * FROM snapshots").fetchall() == before
        db.execute("CREATE TABLE future_format(id INTEGER PRIMARY KEY)")
    db.close()
    before = database.read_bytes()
    invoke("game", "add", "--title", "unexpected", error="UNSUPPORTED_SCHEMA")
    assert before == database.read_bytes()


if __name__ == "__main__":
    _, binary, mode, directory = sys.argv
    cli = Path(binary).resolve(strict=True)
    exchange = Path(directory)
    if os.getenv("ATRIBOX_AGENT_TOKEN") or not __debug__:
        raise RuntimeError("Use a test account with Python assertions enabled")
    with TemporaryDirectory(prefix="atribox-exchange-") as tmp:
        root = Path(tmp)
        profile = root / "profile"
        target = root / "remote"
        versions = invoke("version")
        assert versions["version"] and versions["database_schema_version"] == 1
        assert versions["sync_protocol_version"] == 2 and versions["snapshot_schema_version"] == 1
        assert versions["agent_api_version"] == versions["cli_schema_version"] == 1
        if mode == "write":
            fixture = prepare()
            exchange.mkdir()
            (exchange / "expected.json").write_text(json.dumps(fixture), encoding="utf-8")
            shutil.copytree(target, exchange / "remote")
        elif mode == "read":
            fixture = json.loads((exchange / "expected.json").read_text(encoding="utf-8"))
            shutil.copytree(exchange / "remote", target)
            installation = receive(fixture)
            profile = root / "readback"
            connect()
            invoke("sync", "import", "--remote", "exchange", "--remote-game", fixture["session"]["game_id"], "--yes")
            assert invoke("session", "list") == [dict(fixture["session"], seconds=68, revision=3)]
            profile = root / "profile"
            reject_future(installation, fixture["snapshot"])
        else:
            raise ValueError(mode)
        print(sys.platform, mode, versions)
