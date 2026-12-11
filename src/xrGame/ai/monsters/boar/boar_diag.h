#pragma once

// Boar behaviour diagnostics (branch boar-diag, not for release).
// ai_boar_diag 0 = off, 1 = boars within 60 m of the actor, 2 = every boar.
// Lines start with [BoarDiag]; at most 200 lines per second in total.

class CBaseMonster;
struct MotionID;

extern int ps_ai_boar_diag;

bool boar_diag_enabled(const CBaseMonster* monster);
void boar_diag_msg(const CBaseMonster* monster, LPCSTR format, ...);
// name of a motion as the monster's animation table knows it, else "slot:idx" or "INVALID"
LPCSTR boar_diag_motion(CBaseMonster* monster, const MotionID& motion, LPSTR output, u32 capacity);
