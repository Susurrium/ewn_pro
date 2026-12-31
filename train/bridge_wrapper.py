"""ctypes wrapper around ewn_bridge.dll for batched C++ tree expansion and exact backup."""

from __future__ import annotations

import ctypes
import os
from pathlib import Path
from typing import Tuple

import numpy as np


class EwnBridge:
    def __init__(self, dll_path: str | Path, tb_dir: str | Path = "train/workspace/tb", num_threads: int = 16):
        dll_path = Path(dll_path).resolve()
        if not dll_path.exists():
            raise FileNotFoundError(f"ewn_bridge library not found: {dll_path}")

        if os.name == "nt":
            os.add_dll_directory(str(dll_path.parent))
        self.lib = ctypes.CDLL(str(dll_path))
        self._bind_signatures()

        self.tb_flags = self.lib.bridge_init(str(Path(tb_dir).resolve()).encode("utf-8"), int(num_threads))
        self.cover_table = np.zeros((64, 6), dtype=np.float32)
        self.lib.bridge_get_cover_table(self.cover_table.ctypes.data_as(ctypes.POINTER(ctypes.c_float)))

    def _bind_signatures(self) -> None:
        lib = self.lib
        c_i8_p = ctypes.POINTER(ctypes.c_int8)
        c_u8_p = ctypes.POINTER(ctypes.c_uint8)
        c_u16_p = ctypes.POINTER(ctypes.c_uint16)
        c_i32_p = ctypes.POINTER(ctypes.c_int32)
        c_u64_p = ctypes.POINTER(ctypes.c_uint64)
        c_f32_p = ctypes.POINTER(ctypes.c_float)

        lib.bridge_init.argtypes = [ctypes.c_char_p, ctypes.c_int]
        lib.bridge_init.restype = ctypes.c_int

        lib.bridge_get_cover_table.argtypes = [c_f32_p]
        lib.bridge_get_cover_table.restype = None

        lib.bridge_create_session.argtypes = []
        lib.bridge_create_session.restype = ctypes.c_void_p

        lib.bridge_destroy_session.argtypes = [ctypes.c_void_p]
        lib.bridge_destroy_session.restype = None

        lib.bridge_setup_games.argtypes = [c_i32_p, c_i32_p, ctypes.c_int, c_i8_p, c_u8_p]
        lib.bridge_setup_games.restype = None

        lib.bridge_step_games.argtypes = [c_i8_p, c_u8_p, c_u8_p, ctypes.c_int, c_i8_p]
        lib.bridge_step_games.restype = None

        lib.bridge_probe_tb_batch.argtypes = [c_i8_p, c_u8_p, ctypes.c_int, c_f32_p]
        lib.bridge_probe_tb_batch.restype = None

        lib.bridge_eval_heuristic_batch.argtypes = [c_i8_p, c_u8_p, ctypes.c_int, c_f32_p]
        lib.bridge_eval_heuristic_batch.restype = None

        lib.bridge_expand_batch.argtypes = [ctypes.c_void_p, c_i8_p, c_u8_p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
        lib.bridge_expand_batch.restype = ctypes.c_int

        lib.bridge_get_leaves.argtypes = [ctypes.c_void_p, c_i8_p, c_u8_p]
        lib.bridge_get_leaves.restype = None

        lib.bridge_backup_batch.argtypes = [
            ctypes.c_void_p, c_f32_p, c_u8_p, c_f32_p, c_u8_p, c_u8_p, c_f32_p
        ]
        lib.bridge_backup_batch.restype = None

        lib.bridge_tb_moves_batch.argtypes = [
            c_i8_p, c_u8_p, c_u8_p, ctypes.c_int, c_u8_p, c_u8_p, c_f32_p
        ]
        lib.bridge_tb_moves_batch.restype = None

        lib.bridge_search_heuristic_batch.argtypes = [
            c_i8_p, c_u8_p, c_u8_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, c_u8_p
        ]
        lib.bridge_search_heuristic_batch.restype = None

        lib.bridge_eval_nnue_file_batch.argtypes = [
            ctypes.c_char_p, c_i8_p, c_u8_p, ctypes.c_int, c_f32_p
        ]
        lib.bridge_eval_nnue_file_batch.restype = ctypes.c_int

        lib.bridge_eval_nnue_file_batch_mode.argtypes = [
            ctypes.c_char_p, c_i8_p, c_u8_p, ctypes.c_int, ctypes.c_int, c_f32_p
        ]
        lib.bridge_eval_nnue_file_batch_mode.restype = ctypes.c_int

        lib.bridge_canonicalize_8way_batch.argtypes = [
            c_i8_p, c_u8_p, ctypes.c_int, c_i8_p, c_u64_p
        ]
        lib.bridge_canonicalize_8way_batch.restype = None

        lib.bridge_race_prob_batch.argtypes = [
            c_i8_p, c_u8_p, ctypes.c_int, c_f32_p
        ]
        lib.bridge_race_prob_batch.restype = None

        lib.bridge_extract_features_v2_batch.argtypes = [
            c_i8_p, c_u8_p, ctypes.c_int, c_u16_p, c_i32_p, c_f32_p, c_f32_p
        ]
        lib.bridge_extract_features_v2_batch.restype = None

        lib.bridge_extract_proto_a_batch.argtypes = [
            c_i8_p, c_u8_p, ctypes.c_int, c_u16_p, c_i32_p, c_f32_p, c_f32_p
        ]
        lib.bridge_extract_proto_a_batch.restype = None

        lib.bridge_expand_batch_canon8.argtypes = [
            ctypes.c_void_p, c_i8_p, c_u8_p, ctypes.c_int, ctypes.c_int, ctypes.c_int
        ]
        lib.bridge_expand_batch_canon8.restype = ctypes.c_int

        lib.bridge_sample_tb_k4_batch.argtypes = [
            ctypes.c_uint64, ctypes.c_int, c_i8_p, c_u8_p, c_f32_p
        ]
        lib.bridge_sample_tb_k4_batch.restype = None

        lib.bridge_sample_5piece_batch.argtypes = [
            ctypes.c_uint64, ctypes.c_int, c_i8_p, c_u8_p
        ]
        lib.bridge_sample_5piece_batch.restype = None

    def create_session(self) -> int:
        return self.lib.bridge_create_session()

    def destroy_session(self, handle: int) -> None:
        if handle:
            self.lib.bridge_destroy_session(ctypes.c_void_p(handle))

    def setup_games(self, red_codes: np.ndarray, blue_codes: np.ndarray) -> Tuple[np.ndarray, np.ndarray]:
        red_c = np.ascontiguousarray(red_codes, dtype=np.int32)
        blue_c = np.ascontiguousarray(blue_codes, dtype=np.int32)
        n = len(red_c)
        pos = np.empty((n, 12), dtype=np.int8)
        stm = np.empty((n,), dtype=np.uint8)
        self.lib.bridge_setup_games(
            red_c.ctypes.data_as(ctypes.POINTER(ctypes.c_int32)),
            blue_c.ctypes.data_as(ctypes.POINTER(ctypes.c_int32)),
            n,
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
        )
        return pos, stm

    def step_games(self, pos: np.ndarray, stm: np.ndarray, moves: np.ndarray) -> np.ndarray:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        moves = np.ascontiguousarray(moves, dtype=np.uint8)
        n = len(stm)
        winners = np.empty((n,), dtype=np.int8)
        self.lib.bridge_step_games(
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            moves.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            winners.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
        )
        return winners

    def probe_tb_batch(self, pos: np.ndarray, stm: np.ndarray) -> np.ndarray:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        n = len(stm)
        out = np.empty((n,), dtype=np.float32)
        self.lib.bridge_probe_tb_batch(
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            out.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
        )
        return out

    def eval_heuristic_batch(self, pos: np.ndarray, stm: np.ndarray) -> np.ndarray:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        n = len(stm)
        out = np.empty((n,), dtype=np.float32)
        self.lib.bridge_eval_heuristic_batch(
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            out.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
        )
        return out

    def expand_batch(
        self, handle: int, pos: np.ndarray, stm: np.ndarray, depth: int, use_tb: bool = True
    ) -> Tuple[np.ndarray, np.ndarray]:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        n = len(stm)
        num_leaves = self.lib.bridge_expand_batch(
            ctypes.c_void_p(handle),
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            int(depth),
            1 if use_tb else 0,
        )
        leaf_pos = np.empty((num_leaves, 12), dtype=np.int8)
        leaf_stm = np.empty((num_leaves,), dtype=np.uint8)
        if num_leaves > 0:
            self.lib.bridge_get_leaves(
                ctypes.c_void_p(handle),
                leaf_pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
                leaf_stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            )
        return leaf_pos, leaf_stm

    def backup_batch(
        self,
        handle: int,
        pos: np.ndarray,
        stm: np.ndarray,
        leaf_vals: np.ndarray,
        dice: np.ndarray,
    ) -> Tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
        n = len(stm)
        lv = np.ascontiguousarray(leaf_vals, dtype=np.float32)
        dc = np.ascontiguousarray(dice, dtype=np.uint8)

        chance_v = np.empty((n,), dtype=np.float32)
        move_cnt = np.empty((n,), dtype=np.uint8)
        moves = np.zeros((n, 6, 3), dtype=np.uint8)
        move_q = np.zeros((n, 6), dtype=np.float32)

        lv_ptr = lv.ctypes.data_as(ctypes.POINTER(ctypes.c_float)) if len(lv) > 0 else ctypes.POINTER(ctypes.c_float)()
        self.lib.bridge_backup_batch(
            ctypes.c_void_p(handle),
            lv_ptr,
            dc.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            chance_v.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
            move_cnt.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            moves.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            move_q.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
        )

        # Fill exact TB moves for any root that hit 1v1/2v1/2v2 directly
        tb_idx = np.where((move_cnt == 0) & (dc >= 1))[0]
        if len(tb_idx) > 0:
            sub_pos = np.ascontiguousarray(pos[tb_idx], dtype=np.int8)
            sub_stm = np.ascontiguousarray(stm[tb_idx], dtype=np.uint8)
            sub_dc = np.ascontiguousarray(dc[tb_idx], dtype=np.uint8)
            sub_cnt = np.empty((len(tb_idx),), dtype=np.uint8)
            sub_mv = np.zeros((len(tb_idx), 6, 3), dtype=np.uint8)
            sub_q = np.zeros((len(tb_idx), 6), dtype=np.float32)
            self.lib.bridge_tb_moves_batch(
                sub_pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
                sub_stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
                sub_dc.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
                len(tb_idx),
                sub_cnt.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
                sub_mv.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
                sub_q.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
            )
            move_cnt[tb_idx] = sub_cnt
            moves[tb_idx] = sub_mv
            move_q[tb_idx] = sub_q

        return chance_v, move_cnt, moves, move_q

    def search_heuristic_batch(
        self, pos: np.ndarray, stm: np.ndarray, dice: np.ndarray, max_depth: int = 3, time_limit_ms: int = 0
    ) -> np.ndarray:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        dice = np.ascontiguousarray(dice, dtype=np.uint8)
        n = len(stm)
        out = np.empty((n, 3), dtype=np.uint8)
        self.lib.bridge_search_heuristic_batch(
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            dice.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            int(max_depth),
            int(time_limit_ms),
            out.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
        )
        return out

    def eval_nnue_file_batch(
        self, nnue_path: str | Path, pos: np.ndarray, stm: np.ndarray, mode: int = 0
    ) -> np.ndarray:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        n = len(stm)
        out = np.empty((n,), dtype=np.float32)
        ok = self.lib.bridge_eval_nnue_file_batch_mode(
            str(Path(nnue_path).resolve()).encode("utf-8"),
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            int(mode),
            out.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
        )
        if not ok:
            raise RuntimeError(f"C++ nnue_load_file_into failed for {nnue_path}")
        return out

    def canonicalize_8way_batch(self, pos: np.ndarray, stm: np.ndarray) -> Tuple[np.ndarray, np.ndarray]:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        n = len(stm)
        cpos = np.empty((n, 12), dtype=np.int8)
        chash = np.empty((n,), dtype=np.uint64)
        self.lib.bridge_canonicalize_8way_batch(
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            cpos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            chash.ctypes.data_as(ctypes.POINTER(ctypes.c_uint64)),
        )
        return cpos, chash

    def race_prob_batch(self, pos: np.ndarray, stm: np.ndarray) -> np.ndarray:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        n = len(stm)
        out = np.empty((n,), dtype=np.float32)
        self.lib.bridge_race_prob_batch(
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            out.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
        )
        return out

    def extract_features_v2_batch(
        self, pos: np.ndarray, stm: np.ndarray
    ) -> Tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        n = len(stm)
        sparse = np.zeros((n, 256), dtype=np.uint16)
        num_sp = np.empty((n,), dtype=np.int32)
        dense = np.empty((n, 24), dtype=np.float32)
        logit_r = np.empty((n,), dtype=np.float32)
        self.lib.bridge_extract_features_v2_batch(
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            sparse.ctypes.data_as(ctypes.POINTER(ctypes.c_uint16)),
            num_sp.ctypes.data_as(ctypes.POINTER(ctypes.c_int32)),
            dense.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
            logit_r.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
        )
        return sparse, num_sp, dense, logit_r

    def extract_proto_a_batch(
        self, pos: np.ndarray, stm: np.ndarray
    ) -> Tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        n = len(stm)
        sparse = np.zeros((n, 12), dtype=np.uint16)
        num_sp = np.empty((n,), dtype=np.int32)
        dense = np.empty((n, 32), dtype=np.float32)
        logit_r = np.empty((n,), dtype=np.float32)
        self.lib.bridge_extract_proto_a_batch(
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            sparse.ctypes.data_as(ctypes.POINTER(ctypes.c_uint16)),
            num_sp.ctypes.data_as(ctypes.POINTER(ctypes.c_int32)),
            dense.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
            logit_r.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
        )
        return sparse, num_sp, dense, logit_r

    def expand_batch_canon8(
        self, handle: int, pos: np.ndarray, stm: np.ndarray, depth: int, use_tb: bool = True
    ) -> Tuple[np.ndarray, np.ndarray]:
        pos = np.ascontiguousarray(pos, dtype=np.int8)
        stm = np.ascontiguousarray(stm, dtype=np.uint8)
        n = len(stm)
        num_leaves = self.lib.bridge_expand_batch_canon8(
            ctypes.c_void_p(handle),
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            n,
            int(depth),
            1 if use_tb else 0,
        )
        leaf_pos = np.empty((num_leaves, 12), dtype=np.int8)
        leaf_stm = np.empty((num_leaves,), dtype=np.uint8)
        if num_leaves > 0:
            self.lib.bridge_get_leaves(
                ctypes.c_void_p(handle),
                leaf_pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
                leaf_stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            )
        return leaf_pos, leaf_stm

    def sample_tb_k4_batch(self, seed: int, count: int) -> Tuple[np.ndarray, np.ndarray, np.ndarray]:
        pos = np.empty((count, 12), dtype=np.int8)
        stm = np.empty((count,), dtype=np.uint8)
        vals = np.empty((count,), dtype=np.float32)
        self.lib.bridge_sample_tb_k4_batch(
            ctypes.c_uint64(seed),
            int(count),
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
            vals.ctypes.data_as(ctypes.POINTER(ctypes.c_float)),
        )
        return pos, stm, vals

    def sample_5piece_batch(self, seed: int, count: int) -> Tuple[np.ndarray, np.ndarray]:
        pos = np.empty((count, 12), dtype=np.int8)
        stm = np.empty((count,), dtype=np.uint8)
        self.lib.bridge_sample_5piece_batch(
            ctypes.c_uint64(seed),
            int(count),
            pos.ctypes.data_as(ctypes.POINTER(ctypes.c_int8)),
            stm.ctypes.data_as(ctypes.POINTER(ctypes.c_uint8)),
        )
        return pos, stm
