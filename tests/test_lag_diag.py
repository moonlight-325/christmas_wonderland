"""렉 진단 로그 형식과 창 추적 최적화(소스 구조) 점검. Qt/Windows 없이 돈다."""
import json
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

# 모듈 로드 시점에 진짜 모듈을 잡아 둔다: test_top_overlay_fit 이 이후에 core.i18n 을 가짜로 바꿔치기하므로, 테스트 안에서 import 하면 가짜를 받는다.
from core import i18n  # noqa: E402
from snow.diag import lag_report  # noqa: E402


def src(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def width(text):
    return sum(2 if ord(c) > 0x2E7F else 1 for c in text)


def info(**kw):
    d = dict(gap=77.0, want=33.3, step=0.1, decor=0.1, update=0.0, paint=6.4, paint_top=1.2, track=1.0, collect=0.9,
             calc={"커서": 0.0, "눈": 0.0, "눈사람": 0.0}, perf={"peaks": 0.0, "parcels": 0.0}, pstat={"a": 1.0}, reservoir=0,
             flakes=232, parcels=0, piles=3, cells=1382, cells_max=640, surfaces=2, ov=1, ov_top=1, hits=1019, builds=115, after=62.7)
    d.update(kw)
    return d


class LagLogFormat(unittest.TestCase):
    """느릴 때 [렉 진단]/[프레임 진단]/[덩어리 진단] 세 건으로 갈라져 있던 로그를 한 건(lag_report)으로 합쳤다."""

    def test_single_record_with_tree_lines(self):
        lines = lag_report(info()).split("\n")
        self.assertEqual(lines[0], "[렉 진단] 프레임 간격 77.0ms (목표 33.3ms)")
        self.assertIn("설명되지 않는 시간 68.2ms", lines[1])
        self.assertTrue(lines[1].startswith("  ├ "))
        self.assertTrue(any(l.startswith("  └ ") for l in lines))
        self.assertIn("마지막 그리기 끝~이번 틱 62.7ms", "\n".join(lines))        # 예전 [프레임 진단] 내용
        self.assertEqual(len(lines), 8)

    def test_lines_are_short_enough_not_to_wrap(self):
        """콘솔(약 120칸)에서 앞머리(시각·레벨·이름, 약 31칸)를 빼고도 줄이 꺾이지 않아야 한다."""
        for txt in (lag_report(info()), lag_report(info(perf={"parcels": 9.5}, pstat={"합치기": 4.0}, reservoir=7))):
            for line in txt.split("\n")[1:]:
                self.assertLessEqual(width(line), 84, line)

    def test_quiet_parts_are_omitted(self):
        txt = lag_report(info(gap=40.0, after=-1.0))
        self.assertNotIn("느린 구간", txt)       # 전부 1ms 미만이면 줄을 만들지 않는다
        self.assertNotIn("보관함", txt)
        self.assertNotIn("마지막 그리기", txt)
        self.assertEqual(len(txt.split("\n")), 6)

    def test_slow_parts_and_parcels_are_listed(self):
        txt = lag_report(info(perf={"parcels": 9.5, "melt": 0.2}, pstat={"합치기": 4.0, "충돌": 3.0}, reservoir=7))
        self.assertIn("느린 구간  parcels 9.5", txt)
        self.assertNotIn("melt", txt)
        self.assertIn("덩어리    합치기 4.0 / 충돌 3.0 | 보관함 7", txt)

    def test_english_templates_exist_and_match(self):
        import re as _re
        en = json.loads(src("assets/lang/en.json"))
        i18n.set_language("en")
        try:
                txt = lag_report(info(perf={"parcels": 9.5}, pstat={"a": 1.0}, reservoir=1))
        finally:
            i18n.set_language("ko")
        self.assertIn("[Lag diagnostic]", txt)
        self.assertIn("Surfaces", txt)
        for ko, v in en.items():
            if ko.startswith(("[렉 진단]", "합계  ", "구간(ms)", "그리기  ", "눈    ", "표면  ", "느린 구간", "덩어리  ", "의심  ")):
                self.assertEqual(_re.findall(r"%[-\d.]*[sdf]", ko), _re.findall(r"%[-\d.]*[sdf]", v), ko)

    def test_engine_logs_one_record(self):
        e = src("snow/engine.py")
        self.assertIn("lag_report({", e)
        self.assertNotIn("[프레임 진단]", e)
        self.assertNotIn("[덩어리 진단]", e)


class TrackingOptimisation(unittest.TestCase):
    def test_snapshot_caches_static_window_info(self):
        w = src("snow/winapi.py")
        self.assertIn("def _static_info", w)
        # Z-order 를 만지는 함수들은 캐시를 쓰지 않는다 (기존 창 동작 보존)
        for name in ("_taskbar_rects", "_desktop_above", "_above_desktop_target"):
            a = w.index("def " + name)
            b = w.index("\ndef ", a + 1)
            body = w[a:b]
            self.assertNotIn("_class_name(", body, name)
            self.assertNotIn("_pid(", body, name)

    def test_track_tick_skips_only_when_unchanged(self):
        e = src("snow/engine.py")
        a = e.index("    def _track_tick(self):")
        b = e.index("    def _check_fullscreen(self):")
        body = e[a:b]
        self.assertIn("TRACK_FULL_EVERY", body)              # 안전망: 가끔은 전부 다시 계산
        self.assertIn("self._check_fullscreen()", body)      # 전체화면 확인은 매번
        self.assertIn("self._collect_ms", body)
        self.assertIn("self.world.set_obstacles", body)
        self.assertIn("self._track_sig = None", e)           # 추적을 껐다 켜면 처음부터 계산

    def test_decor_tick_keeps_fallback_and_has_no_zorder_calls(self):
        e = src("snow/engine.py")
        a = e.index("    def _decor_tick(self):")
        b = e.index("    def _lag_check(self")
        body = e[a:b]
        self.assertIn("DECOR_OCC_EVERY", body)               # 창 추적이 꺼져 있을 때는 예전 주기 그대로
        self.assertIn("DECOR_OCC_IDLE_EVERY", body)
        for token in ("keep_top", "settle", "SetWindowPos", "keep_bottom"):
            self.assertNotIn(token, body)

    def test_overlay_counts_pile_cache(self):
        o = src("snow/overlay.py")
        self.assertIn("self.cache_hits += 1", o)
        self.assertIn("self.cache_builds += 1", o)


if __name__ == "__main__":
    unittest.main()
