/*
 * Engine-side ESP / aim-assist module for the z0h1xx3D Xash3D client.
 * This module uses the engine's client state and ref_api exports directly.
 */
#include "common.h"
#include "cl_cheat.h"
#include "client.h"
#include "ref_api.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static CVAR_DEFINE_AUTO( cheat_esp,        "0", 0, "enable ESP" );
static CVAR_DEFINE_AUTO( cheat_esp_box,    "1", 0, "0 off, 1 box, 2 corner, 3 rounded" );
static CVAR_DEFINE_AUTO( cheat_esp_team,   "0", 0, "show teammates" );
static CVAR_DEFINE_AUTO( cheat_esp_name,   "1", 0, "show player names" );
static CVAR_DEFINE_AUTO( cheat_esp_dist,   "0", 0, "show player distance" );
static CVAR_DEFINE_AUTO( cheat_esp_lines,  "0", 0, "draw snaplines" );
static CVAR_DEFINE_AUTO( cheat_esp_head,   "0", 0, "draw head marker" );
static CVAR_DEFINE_AUTO( cheat_esp_vis,    "1", 0, "colour visible players differently" );
static CVAR_DEFINE_AUTO( cheat_esp_visible_only, "1", 0, "hide ESP when a player is not visible" );
static CVAR_DEFINE_AUTO( cheat_aimbot,     "0", 0, "enable aim assist" );
static CVAR_DEFINE_AUTO( cheat_aim_fov,    "30", 0, "aim-assist field of view in degrees" );
static CVAR_DEFINE_AUTO( cheat_aim_smooth, "1", 0, "aim smoothing (1 is immediate)" );
static CVAR_DEFINE_AUTO( cheat_aim_visible,"1", 0, "aim at visible targets only" );
static CVAR_DEFINE_AUTO( cheat_aim_silent, "0", 0, "do not change the rendered view angles" );
static CVAR_DEFINE_AUTO( cheat_aim_always, "0", 0, "aim without holding attack" );
static CVAR_DEFINE_AUTO( cheat_aim_headz,  "22", 0, "head offset above player origin" );
static CVAR_DEFINE_AUTO( cheat_aim_bone,  "0", 0, "aim point: 0 head, 1 chest, 2 stomach" );
static CVAR_DEFINE_AUTO( cheat_aim_target, "0", 0, "0 enemies, 1 teammates, 2 all players" );
static CVAR_DEFINE_AUTO( cheat_aim_predict,"1", 0, "lead moving targets" );
static CVAR_DEFINE_AUTO( cheat_aim_lead,   "80", 0, "prediction horizon in milliseconds" );
static CVAR_DEFINE_AUTO( cheat_aim_rage,   "0", 0, "instant silent aim while enabled" );
static CVAR_DEFINE_AUTO( cheat_aim_circle, "0", 0, "draw aim field-of-view indicator" );
static CVAR_DEFINE_AUTO( cheat_norecoil,   "0", 0, "compensate punch angle" );


static qboolean cheat_menu_open;
static int cheat_menu_page;
static int cheat_menu_subtab[4];
static int cheat_menu_touch_id = -1;
static int cheat_menu_capture_kind = 0;
static int cheat_menu_capture_index = -1;
static float cheat_menu_scale = 1.0f;
static int cheat_menu_x, cheat_menu_y;

enum { CHEAT_UI_TOGGLE, CHEAT_UI_SLIDER, CHEAT_UI_COMBO };
enum { CHEAT_CAPTURE_NONE, CHEAT_CAPTURE_CLOSE, CHEAT_CAPTURE_TAB, CHEAT_CAPTURE_SUBTAB, CHEAT_CAPTURE_ITEM };

typedef struct cheat_menu_item_s
{
	const char *label;
	const char *cvar;
	float minValue, maxValue, step;
	int kind;
} cheat_menu_item_t;

#define UI_T(c,l) { l, c, 0.0f, 1.0f, 1.0f, CHEAT_UI_TOGGLE }
#define UI_S(c,l,lo,hi,st) { l, c, lo, hi, st, CHEAT_UI_SLIDER }
#define UI_C(c,l,lo,hi) { l, c, lo, hi, 1.0f, CHEAT_UI_COMBO }

static const cheat_menu_item_t ui_main[] = {
	UI_T("cheat_esp", "Enable ESP"), UI_T("cheat_aimbot", "Enable Aimbot"),
	UI_T("cheat_aim_silent", "Silent Aim"), UI_T("cheat_norecoil", "No Recoil"),
	UI_T("cheat_aim_circle", "FOV Indicator"), UI_T("cheat_aim_always", "Aim Without Fire"),
	UI_T("cheat_aim_rage", "Rage Mode"), UI_T("cheat_aim_predict", "Target Prediction")
};
static const cheat_menu_item_t ui_aim_general[] = {
	UI_T("cheat_aimbot", "Enable Aimbot"), UI_S("cheat_aim_fov", "Aim FOV", 1, 180, 1),
	UI_S("cheat_aim_smooth", "Aim Smoothing", 1, 20, 1), UI_C("cheat_aim_bone", "Aim Point", 0, 2),
	UI_C("cheat_aim_target", "Target Selection", 0, 2), UI_T("cheat_aim_visible", "Visible Targets Only")
};
static const cheat_menu_item_t ui_aim_silent[] = {
	UI_T("cheat_aim_silent", "Enable Silent Aim"), UI_T("cheat_aim_rage", "Rage Mode"),
	UI_T("cheat_aim_always", "Aim Without Fire"), UI_T("cheat_norecoil", "No Recoil")
};
static const cheat_menu_item_t ui_aim_advanced[] = {
	UI_T("cheat_aim_predict", "Predict Target Movement"), UI_S("cheat_aim_lead", "Prediction Lead (ms)", 0, 200, 5),
	UI_T("cheat_aim_circle", "Draw FOV Indicator"), UI_S("cheat_aim_headz", "Head Height", 8, 36, 1)
};
static const cheat_menu_item_t ui_wall_esp[] = {
	UI_T("cheat_esp", "Enable ESP"), UI_C("cheat_esp_box", "Box Style", 0, 3),
	UI_T("cheat_esp_team", "Show Teammates"), UI_T("cheat_esp_visible_only", "Visible Players Only"),
	UI_T("cheat_esp_vis", "Visible Player Tint"), UI_T("cheat_esp_name", "Player Names"),
	UI_T("cheat_esp_dist", "Player Distance"), UI_T("cheat_esp_lines", "Snaplines"),
	UI_T("cheat_esp_head", "Head Marker")
};
static const cheat_menu_item_t ui_visual_overlay[] = {
	UI_T("cheat_esp_name", "Player Names"), UI_T("cheat_esp_dist", "Player Distance"),
	UI_T("cheat_esp_lines", "Snaplines"), UI_T("cheat_esp_head", "Head Marker"),
	UI_C("cheat_esp_box", "Box Style", 0, 3)
};
static const cheat_menu_item_t ui_visual_indicators[] = {
	UI_T("cheat_aim_circle", "Aim FOV Circle"), UI_T("cheat_esp_vis", "Visible Player Tint")
};

static const char *const ui_tabs[] = { "MAIN", "AIMBOT", "WALLHACK", "VISUALS" };
static const char *const ui_aim_subtabs[] = { "General", "Silent Aim", "Advanced" };
static const char *const ui_wall_subtabs[] = { "ESP" };
static const char *const ui_visual_subtabs[] = { "Overlay", "Indicators" };


static void Cheat_MenuFill(int x, int y, int w, int h, int r, int g, int b, int a)
{
	if (w > 0 && h > 0 && ref.dllFuncs.FillRGBA)
		ref.dllFuncs.FillRGBA(kRenderTransAlpha, (float)x, (float)y, (float)w, (float)h,
			(byte)r, (byte)g, (byte)b, (byte)a);
}

static void Cheat_MenuText(int x, int y, const char *value, int r, int g, int b)
{
	rgba_t color = { (byte)r, (byte)g, (byte)b, 255 };
	if (value && *value) Con_DrawString(x, y, value, color);
}

static void Cheat_MenuGeometry(void)
{
	float sx, sy;
	int sw = refState.width, sh = refState.height;
	sx = (float)(sw - 16) / 830.0f;
	sy = (float)(sh - 16) / 490.0f;
	cheat_menu_scale = Q_min(sx, sy);
	if (cheat_menu_scale > 1.0f) cheat_menu_scale = 1.0f;
	if (cheat_menu_scale < 0.55f) cheat_menu_scale = 0.55f;
	cheat_menu_x = (sw - (int)(830.0f * cheat_menu_scale)) / 2;
	cheat_menu_y = (sh - (int)(490.0f * cheat_menu_scale)) / 2;
}

static int Cheat_UX(int value) { return cheat_menu_x + (int)(value * cheat_menu_scale + 0.5f); }
static int Cheat_UY(int value) { return cheat_menu_y + (int)(value * cheat_menu_scale + 0.5f); }
static int Cheat_US(int value) { return Q_max(1, (int)(value * cheat_menu_scale + 0.5f)); }

static void Cheat_MenuRect(int x, int y, int w, int h, int r, int g, int b, int a)
{
	Cheat_MenuFill(Cheat_UX(x), Cheat_UY(y), Cheat_US(w), Cheat_US(h), r, g, b, a);
}

static void Cheat_MenuLabel(int x, int y, const char *value, int r, int g, int b)
{
	Cheat_MenuText(Cheat_UX(x), Cheat_UY(y), value, r, g, b);
}

static const cheat_menu_item_t *Cheat_MenuItems(int *count)
{
	const cheat_menu_item_t *items = NULL;
	*count = 0;
	if (cheat_menu_page == 0) { items = ui_main; *count = sizeof(ui_main)/sizeof(ui_main[0]); }
	else if (cheat_menu_page == 1)
	{
		if (cheat_menu_subtab[1] == 1) { items = ui_aim_silent; *count = sizeof(ui_aim_silent)/sizeof(ui_aim_silent[0]); }
		else if (cheat_menu_subtab[1] == 2) { items = ui_aim_advanced; *count = sizeof(ui_aim_advanced)/sizeof(ui_aim_advanced[0]); }
		else { items = ui_aim_general; *count = sizeof(ui_aim_general)/sizeof(ui_aim_general[0]); }
	}
	else if (cheat_menu_page == 2) { items = ui_wall_esp; *count = sizeof(ui_wall_esp)/sizeof(ui_wall_esp[0]); }
	else
	{
		if (cheat_menu_subtab[3] == 1) { items = ui_visual_indicators; *count = sizeof(ui_visual_indicators)/sizeof(ui_visual_indicators[0]); }
		else { items = ui_visual_overlay; *count = sizeof(ui_visual_overlay)/sizeof(ui_visual_overlay[0]); }
	}
	return items;
}

static int Cheat_MenuSubtabCount(void)
{
	if (cheat_menu_page == 1) return 3;
	if (cheat_menu_page == 2) return 1;
	if (cheat_menu_page == 3) return 2;
	return 0;
}

static const char *Cheat_MenuSubtabName(int index)
{
	if (cheat_menu_page == 1) return ui_aim_subtabs[index];
	if (cheat_menu_page == 2) return ui_wall_subtabs[index];
	return ui_visual_subtabs[index];
}

static float Cheat_MenuClamp(float value, float minValue, float maxValue)
{
	if (value < minValue) return minValue;
	if (value > maxValue) return maxValue;
	return value;
}

static void Cheat_MenuSetSlider(const cheat_menu_item_t *item, int px)
{
	int barX = Cheat_UX(178 + ((cheat_menu_capture_index & 1) ? 316 : 0) + 14);
	int barW = Cheat_US(270);
	float ratio = (float)(px - barX) / (float)Q_max(1, barW);
	float value;
	ratio = Cheat_MenuClamp(ratio, 0.0f, 1.0f);
	value = item->minValue + ratio * (item->maxValue - item->minValue);
	if (item->step > 0.0f) value = item->minValue + floorf((value - item->minValue) / item->step + 0.5f) * item->step;
	Cvar_SetValue(item->cvar, Cheat_MenuClamp(value, item->minValue, item->maxValue));
}

static void Cheat_MenuDrawItem(const cheat_menu_item_t *item, int index)
{
	int col = index & 1, row = index / 2;
	int x = cheat_menu_page == 0 ? 26 + col * 393 : 178 + col * 316;
	int cardW = cheat_menu_page == 0 ? 380 : 302;
	int y = 96 + row * 72;
	float value = Cvar_VariableValue(item->cvar);
	char buf[48];
	Cheat_MenuRect(x, y, cardW, 62, 42, 42, 42, 235);
	Cheat_MenuRect(x, y, 3, 62, 10, 145, 92, 255);
	Cheat_MenuLabel(x + 14, y + 12, item->label, 245, 245, 245);
	if (item->kind == CHEAT_UI_TOGGLE)
	{
		int on = value > 0.0f;
		Cheat_MenuRect(x + cardW - 52, y + 18, 38, 24, on ? 0 : 65, on ? 145 : 65, on ? 85 : 65, 255);
		Cheat_MenuLabel(x + cardW - 45, y + 24, on ? "ON" : "OFF", 255, 255, 255);
	}
	else if (item->kind == CHEAT_UI_SLIDER)
	{
		float ratio = (value - item->minValue) / (item->maxValue - item->minValue);
		if (ratio < 0.0f) ratio = 0.0f;
		if (ratio > 1.0f) ratio = 1.0f;
		Q_snprintf(buf, sizeof(buf), "%.0f", value);
		Cheat_MenuLabel(x + 250, y + 12, buf, 110, 205, 255);
		Cheat_MenuRect(x + 14, y + 39, 270, 9, 62, 62, 62, 255);
		Cheat_MenuRect(x + 14, y + 39, (int)(270.0f * ratio), 9, 0, 155, 220, 255);
		Cheat_MenuRect(x + 10 + (int)(270.0f * ratio), y + 35, 9, 17, 235, 235, 235, 255);
	}
	else
	{
		static const char *const boxNames[] = { "Off", "Full Box", "Corner Box", "Filled" };
		static const char *const aimNames[] = { "Head", "Chest", "Stomach" };
		static const char *const targetNames[] = { "Enemies", "Teammates", "All" };
		const char *name = "Option";
		int v = (int)value;
		if (!strcmp(item->cvar, "cheat_esp_box")) name = boxNames[Q_max(0,Q_min(3,v))];
		else if (!strcmp(item->cvar, "cheat_aim_bone")) name = aimNames[Q_max(0,Q_min(2,v))];
		else if (!strcmp(item->cvar, "cheat_aim_target")) name = targetNames[Q_max(0,Q_min(2,v))];
		Cheat_MenuRect(x + 198, y + 34, 90, 22, 55, 55, 55, 255);
		Cheat_MenuLabel(x + 204, y + 39, name, 240, 240, 240);
	}
}

static void Cheat_MenuDraw(void)
{
	int i, count, subCount;
	const cheat_menu_item_t *items;
	if (!cheat_menu_open || refState.width < 300 || refState.height < 260) return;
	Cheat_MenuGeometry();
	Cheat_MenuFill(0, 0, refState.width, refState.height, 0, 0, 0, 145);
	Cheat_MenuRect(0, 0, 830, 490, 20, 20, 20, 245);
	Cheat_MenuRect(0, 0, 830, 36, 8, 90, 50, 255);
	Cheat_MenuLabel(14, 11, "z0h1xx3D CLIENT", 255, 255, 255);
	Cheat_MenuRect(794, 4, 28, 28, 185, 48, 48, 255);
	Cheat_MenuLabel(803, 10, "X", 255, 255, 255);
	for (i = 0; i < 4; ++i)
	{
		int tx = i * 207;
		Cheat_MenuRect(tx, 40, 207, 28, cheat_menu_page == i ? 55 : 10, cheat_menu_page == i ? 65 : 95, cheat_menu_page == i ? 55 : 58, 255);
		Cheat_MenuLabel(tx + 74, 49, ui_tabs[i], 255, 255, 255);
	}
	Cheat_MenuRect(12, 80, 806, 394, 30, 30, 30, 235);
	subCount = Cheat_MenuSubtabCount();
	if (subCount > 0)
	{
		Cheat_MenuRect(20, 88, 140, 378, 40, 40, 40, 235);
		for (i = 0; i < subCount; ++i)
		{
			int sy = 96 + i * 42;
			Cheat_MenuRect(24, sy, 132, 38, cheat_menu_subtab[cheat_menu_page] == i ? 65 : 40,
				cheat_menu_subtab[cheat_menu_page] == i ? 65 : 40, cheat_menu_subtab[cheat_menu_page] == i ? 82 : 40, 255);
			Cheat_MenuLabel(34, sy + 13, Cheat_MenuSubtabName(i), 235, 235, 235);
		}
	}
	items = Cheat_MenuItems(&count);
	for (i = 0; i < count; ++i) Cheat_MenuDrawItem(&items[i], i);
	Cheat_MenuLabel(18, 478, "Touch a setting to change it  |  Sliders can be dragged", 155, 175, 165);
}

static void Cheat_MenuOpen_f(void)
{
	cheat_menu_open = !cheat_menu_open;
	cheat_menu_touch_id = -1;
	cheat_menu_capture_kind = CHEAT_CAPTURE_NONE;
	Key_SetKeyDest(cheat_menu_open ? key_menu : key_game);
}

int Cheat_MenuTouch(int type, int fingerID, float nx, float ny)
{
	int px = (int)(nx * refState.width), py = (int)(ny * refState.height);
	int lx, ly, count, subCount, index, col, row;
	const cheat_menu_item_t *items;
	if (!cheat_menu_open) return 0;
	Cheat_MenuGeometry();
	lx = (int)((px - cheat_menu_x) / cheat_menu_scale);
	ly = (int)((py - cheat_menu_y) / cheat_menu_scale);
	if (type == 0)
	{
		cheat_menu_touch_id = fingerID;
		cheat_menu_capture_kind = CHEAT_CAPTURE_NONE;
		cheat_menu_capture_index = -1;
		if (lx < 0 || lx >= 830 || ly < 0 || ly >= 490) return 1;
		if (ly >= 4 && ly <= 32 && lx >= 794) cheat_menu_capture_kind = CHEAT_CAPTURE_CLOSE;
		else if (ly >= 40 && ly <= 68)
		{
			cheat_menu_capture_kind = CHEAT_CAPTURE_TAB;
			cheat_menu_capture_index = Q_min(3, Q_max(0, lx / 207));
		}
		else if (ly >= 94 && lx >= 20 && lx <= 160 && (subCount = Cheat_MenuSubtabCount()) > 0)
		{
			index = (ly - 96) / 42;
			if (index >= 0 && index < subCount) { cheat_menu_capture_kind = CHEAT_CAPTURE_SUBTAB; cheat_menu_capture_index = index; }
		}
		else if (ly >= 96 && ly < 458 &&
			(cheat_menu_page == 0 ? (lx >= 26 && lx < 806) : (lx >= 178 && lx < 814)))
		{
			int itemX = cheat_menu_page == 0 ? 26 : 178;
			int itemStep = cheat_menu_page == 0 ? 393 : 316;
			col = (lx - itemX) / itemStep;
			row = (ly - 96) / 72;
			index = row * 2 + col;
			items = Cheat_MenuItems(&count);
			if (col >= 0 && col < 2 && index >= 0 && index < count)
			{
				cheat_menu_capture_kind = CHEAT_CAPTURE_ITEM;
				cheat_menu_capture_index = index;
				if (items[index].kind == CHEAT_UI_SLIDER) Cheat_MenuSetSlider(&items[index], px);
			}
		}
		return 1;
	}
	if (fingerID != cheat_menu_touch_id) return 1;
	items = Cheat_MenuItems(&count);
	if (type == 2 && cheat_menu_capture_kind == CHEAT_CAPTURE_ITEM &&
		cheat_menu_capture_index >= 0 && cheat_menu_capture_index < count &&
		items[cheat_menu_capture_index].kind == CHEAT_UI_SLIDER)
	{
		Cheat_MenuSetSlider(&items[cheat_menu_capture_index], px);
		return 1;
	}
	if (type == 1)
	{
		if (cheat_menu_capture_kind == CHEAT_CAPTURE_CLOSE)
		{
			cheat_menu_open = false;
			Key_SetKeyDest(key_game);
		}
		else if (cheat_menu_capture_kind == CHEAT_CAPTURE_TAB)
		{
			cheat_menu_page = cheat_menu_capture_index;
			cheat_menu_subtab[cheat_menu_page] = 0;
		}
		else if (cheat_menu_capture_kind == CHEAT_CAPTURE_SUBTAB)
			cheat_menu_subtab[cheat_menu_page] = cheat_menu_capture_index;
		else if (cheat_menu_capture_kind == CHEAT_CAPTURE_ITEM && cheat_menu_capture_index >= 0 && cheat_menu_capture_index < count)
		{
			const cheat_menu_item_t *item = &items[cheat_menu_capture_index];
			if (item->kind == CHEAT_UI_TOGGLE)
				Cvar_SetValue(item->cvar, Cvar_VariableValue(item->cvar) > 0.0f ? 0.0f : 1.0f);
			else if (item->kind == CHEAT_UI_COMBO)
			{
				float next = Cvar_VariableValue(item->cvar) + 1.0f;
				if (next > item->maxValue) next = item->minValue;
				Cvar_SetValue(item->cvar, next);
			}
			else Cheat_MenuSetSlider(item, px);
		}
		cheat_menu_touch_id = -1;
		cheat_menu_capture_kind = CHEAT_CAPTURE_NONE;
		cheat_menu_capture_index = -1;
	}
	return 1;
}

int Cheat_MenuKey(int key, int down)
{
	if (!cheat_menu_open) return 1;
	if (!down) return 0;
	if (key == KEY_ESCAPE) { cheat_menu_open = false; Key_SetKeyDest(key_game); return 0; }
	if (key >= '1' && key <= '4') { cheat_menu_page = key - '1'; return 0; }
	return 0;
}

static qboolean Cheat_On( const convar_t *cv )
{
	return cv && cv->value != 0.0f;
}

static float Cheat_Value( const convar_t *cv, float fallback )
{
	return cv ? cv->value : fallback;
}

static float Cheat_NormalizeAngle( float angle )
{
	while( angle > 180.0f ) angle -= 360.0f;
	while( angle < -180.0f ) angle += 360.0f;
	return angle;
}

static void Cheat_AnglesTo( const vec3_t from, const vec3_t to, vec3_t angles )
{
	vec3_t delta;
	float horizontal;
	VectorSubtract( to, from, delta );
	horizontal = sqrtf( delta[0] * delta[0] + delta[1] * delta[1] );
	angles[0] = -(float)( atan2f( delta[2], horizontal ) * 180.0 / M_PI );
	angles[1] =  (float)( atan2f( delta[1], delta[0] ) * 180.0 / M_PI );
	angles[2] = 0.0f;
}

static qboolean Cheat_IsVisible( const vec3_t from, const vec3_t to )
{
	pmtrace_t trace = CL_TraceLine( (vec3_t) { from[0], from[1], from[2] },
		(vec3_t) { to[0], to[1], to[2] }, PM_WORLD_ONLY );
	return trace.fraction >= 0.99f;
}

static qboolean Cheat_WorldToScreen( const vec3_t world, float *x, float *y )
{
	vec3_t screen;
	if( !ref.dllFuncs.WorldToScreen || ref.dllFuncs.WorldToScreen( world, screen ))
		return false;
	/* WorldToScreen returns normalized device coordinates (-1..1), not pixels. */
	*x = (screen[0] + 1.0f) * 0.5f * (float)refState.width;
	*y = (1.0f - screen[1]) * 0.5f * (float)refState.height;
	return (*x >= -refState.width && *x <= refState.width * 2.0f &&
		*y >= -refState.height && *y <= refState.height * 2.0f);
}

static void Cheat_GetAimPoint( const cl_entity_t *ent, vec3_t point )
{
	int bone = (int)Cheat_Value( &cheat_aim_bone, 0.0f );
	float offset = Cheat_Value( &cheat_aim_headz, 22.0f );
	if( bone < 0 ) bone = 0;
	if( bone > 2 ) bone = 2;
	VectorCopy( ent->origin, point );
	if( bone == 1 ) offset = ent->curstate.usehull ? 7.0f : 10.0f;
	else if( bone == 2 ) offset = ent->curstate.usehull ? 0.0f : 1.0f;
	else if( ent->curstate.usehull ) offset -= 9.0f;
	point[2] += offset;
}

static void Cheat_Fill( int x, int y, int w, int h, int r, int g, int b, int a )
{
	if( w <= 0 || h <= 0 || !ref.dllFuncs.FillRGBA ) return;
	ref.dllFuncs.FillRGBA( kRenderTransAlpha, (float)x, (float)y, (float)w, (float)h,
		(byte)r, (byte)g, (byte)b, (byte)a );
}

static void Cheat_DrawBox( int x, int y, int w, int h, int r, int g, int b )
{
	Cheat_Fill( x, y, w, 1, r, g, b, 240 );
	Cheat_Fill( x, y + h - 1, w, 1, r, g, b, 240 );
	Cheat_Fill( x, y, 1, h, r, g, b, 240 );
	Cheat_Fill( x + w - 1, y, 1, h, r, g, b, 240 );
}

static void Cheat_DrawCornerBox( int x, int y, int w, int h, int r, int g, int b )
{
	int lw = Q_max( 3, w / 3 ), lh = Q_max( 3, h / 4 );
	Cheat_Fill( x, y, lw, 1, r, g, b, 245 );
	Cheat_Fill( x, y, 1, lh, r, g, b, 245 );
	Cheat_Fill( x + w - lw, y, lw, 1, r, g, b, 245 );
	Cheat_Fill( x + w - 1, y, 1, lh, r, g, b, 245 );
	Cheat_Fill( x, y + h - 1, lw, 1, r, g, b, 245 );
	Cheat_Fill( x, y + h - lh, 1, lh, r, g, b, 245 );
	Cheat_Fill( x + w - lw, y + h - 1, lw, 1, r, g, b, 245 );
	Cheat_Fill( x + w - 1, y + h - lh, 1, lh, r, g, b, 245 );
}

static void Cheat_DrawText( int x, int y, const char *text, int r, int g, int b )
{
	rgba_t color = { (byte)r, (byte)g, (byte)b, 255 };
	if( text && *text )
		Con_DrawString( x, y, text, color );
}

static cl_entity_t *Cheat_PlayerEntity( int playerIndex )
{
	int entityIndex = playerIndex + 1;
	cl_entity_t *ent;
	if( !clgame.entities || entityIndex < 1 || entityIndex >= clgame.maxEntities )
		return NULL;
	ent = &clgame.entities[entityIndex];
	if( !ent->player || ent->curstate.messagenum != cl.parsecount )
		return NULL;
	return ent;
}

static void Cheat_GetEyePosition( vec3_t eye )
{
	int viewIndex = cl.viewentity;
	if( !clgame.entities ) { VectorClear( eye ); return; }
	if( viewIndex < 0 || viewIndex >= clgame.maxEntities ) viewIndex = cl.playernum + 1;
	if( viewIndex < 0 || viewIndex >= clgame.maxEntities ) { VectorClear( eye ); return; }
	VectorCopy( clgame.entities[viewIndex].origin, eye );
	VectorAdd( eye, cl.viewheight, eye );
}

static void Cheat_DrawESP( void )
{
	vec3_t eye;
	int localTeam;
	if( !Cheat_On( &cheat_esp ) || cls.state != ca_active || cls.demoplayback || !clgame.entities )
		return;
	if( cl.playernum < 0 || cl.playernum >= cl.maxclients ) return;

	Cheat_GetEyePosition( eye );
	{
		cl_entity_t *local = Cheat_PlayerEntity( cl.playernum );
		if( !local ) return;
		localTeam = local->curstate.team;
	}
	for( int i = 0; i < cl.maxclients; ++i )
	{
		cl_entity_t *ent = Cheat_PlayerEntity( i );
		vec3_t top, bottom, head;
		float tx, ty, bx, by;
		int x, y, w, h, r = 248, g = 86, b = 98;
		char label[96];
		qboolean visible;

		if( !ent || i == cl.playernum || !ent->player ) continue;
		if( ent->curstate.health <= 0 || ent->curstate.spectator || ( ent->curstate.effects & EF_NODRAW )) continue;
		if( ent->curstate.team == localTeam && !Cheat_On( &cheat_esp_team )) continue;

		VectorCopy( ent->origin, top );
		VectorCopy( ent->origin, bottom );
		top[2] += ent->curstate.usehull ? 18.0f : 36.0f;
		bottom[2] -= ent->curstate.usehull ? 18.0f : 36.0f;
		if( !Cheat_WorldToScreen( top, &tx, &ty ) || !Cheat_WorldToScreen( bottom, &bx, &by )) continue;

		h = (int)( by - ty );
		if( h < 4 || h > refState.height * 4 ) continue;
		w = h / 2;
		x = (int)tx - w / 2;
		y = (int)ty;
		if( ent->curstate.team == 2 ) { r = 82; g = 168; b = 255; }

		Cheat_GetAimPoint( ent, head );
		visible = Cheat_IsVisible( eye, head );
		if( Cheat_On( &cheat_esp_visible_only ) && !visible ) continue;
		if( Cheat_On( &cheat_esp_vis ) && visible ) { r = 64; g = 238; b = 148; }

		switch( (int)Cheat_Value( &cheat_esp_box, 1.0f ))
		{
		case 1: Cheat_DrawBox( x, y, w, h, r, g, b ); break;
		case 2: Cheat_DrawCornerBox( x, y, w, h, r, g, b ); break;
		case 3: Cheat_Fill( x, y, w, h, r, g, b, 24 ); Cheat_DrawCornerBox( x, y, w, h, r, g, b ); break;
		default: break;
		}

		if( Cheat_On( &cheat_esp_lines ))
		{
			int sx = refState.width / 2, sy = refState.height - 1;
			int ex = (int)bx, ey = (int)by, steps = Q_max( abs( ex - sx ), abs( ey - sy ));
			int k;
			if( steps > 0 && steps < refState.width + refState.height )
				for( k = 0; k <= steps; k += 2 )
					Cheat_Fill( sx + ( ex - sx ) * k / steps, sy + ( ey - sy ) * k / steps, 2, 2, r, g, b, 190 );
		}
		if( Cheat_On( &cheat_esp_head ) && Cheat_WorldToScreen( head, &tx, &ty ))
			Cheat_Fill( (int)tx - 2, (int)ty - 2, 5, 5, 255, 224, 92, 240 );

		if( Cheat_On( &cheat_esp_name ) && cl.players[i].name[0] )
			Cheat_DrawText( x + w / 2 - (int)strlen( cl.players[i].name ) * 3, y - 14, cl.players[i].name, 238, 246, 255 );
		if( Cheat_On( &cheat_esp_dist ))
		{
			vec3_t delta;
			VectorSubtract( ent->origin, eye, delta );
			Q_snprintf( label, sizeof( label ), "%dm", (int)( VectorLength( delta ) * 0.0254f ));
			Cheat_DrawText( x + w / 2 - 10, y + h + 4, label, 196, 220, 248 );
		}
	}
}

static qboolean Cheat_FindTarget( const vec3_t viewAngles, vec3_t targetAngles )
{
	float bestFov = Cheat_Value( &cheat_aim_fov, 30.0f );
	float bestDistance = 999999.0f;
	qboolean found = false;
	int localTeam = 0, targetMode = (int)Cheat_Value( &cheat_aim_target, 0.0f );
	vec3_t eye;
	cl_entity_t *local = Cheat_PlayerEntity( cl.playernum );
	if( !local ) return false;
	localTeam = local->curstate.team;
	Cheat_GetEyePosition( eye );

	for( int i = 0; i < cl.maxclients; ++i )
	{
		cl_entity_t *ent = Cheat_PlayerEntity( i );
		vec3_t point, angles, delta;
		float fov, distance;
		if( !ent || i == cl.playernum ) continue;
		if( ent->curstate.health <= 0 || ent->curstate.spectator || ( ent->curstate.effects & EF_NODRAW )) continue;
		if( targetMode == 0 && ent->curstate.team == localTeam ) continue;
		if( targetMode == 1 && ent->curstate.team != localTeam ) continue;
		Cheat_GetAimPoint( ent, point );
		if( Cheat_On( &cheat_aim_predict ))
		{
			float lead = Cheat_Value( &cheat_aim_lead, 80.0f ) * 0.001f;
			point[0] += ent->curstate.velocity[0] * lead;
			point[1] += ent->curstate.velocity[1] * lead;
			point[2] += ent->curstate.velocity[2] * lead;
		}
		if( Cheat_On( &cheat_aim_visible ) && !Cheat_IsVisible( eye, point )) continue;
		Cheat_AnglesTo( eye, point, angles );
		fov = sqrtf( powf( Cheat_NormalizeAngle( angles[0] - viewAngles[0] ), 2.0f ) +
			powf( Cheat_NormalizeAngle( angles[1] - viewAngles[1] ), 2.0f ));
		if( fov > bestFov ) continue;
		VectorSubtract( point, eye, delta );
		distance = VectorLength( delta );
		if( distance < bestDistance )
		{
			bestDistance = distance;
			bestFov = fov;
			VectorCopy( angles, targetAngles );
			found = true;
		}
	}
	return found;
}

void Cheat_CreateMove( float frametime, usercmd_t *cmd, int active )
{
	vec3_t viewAngles, targetAngles;
	float smooth;
	(void)frametime;
	if( !cmd || !active || cls.state != ca_active || cls.demoplayback ) return;

	if( Cheat_On( &cheat_norecoil ))
		VectorSubtract( cmd->viewangles, cl.punchangle, cmd->viewangles );
	if( !Cheat_On( &cheat_aimbot )) return;
	if( !Cheat_On( &cheat_aim_rage ) && !Cheat_On( &cheat_aim_always ) && !( cmd->buttons & IN_ATTACK )) return;

	VectorCopy( cmd->viewangles, viewAngles );
	if( !Cheat_FindTarget( viewAngles, targetAngles )) return;
	smooth = Cheat_On( &cheat_aim_rage ) ? 1.0f : Cheat_Value( &cheat_aim_smooth, 1.0f );
	if( smooth <= 1.0f || Cheat_On( &cheat_aim_silent ) || Cheat_On( &cheat_aim_rage ))
		VectorCopy( targetAngles, cmd->viewangles );
	else
	{
		vec3_t delta;
		VectorSubtract( targetAngles, viewAngles, delta );
		delta[0] = Cheat_NormalizeAngle( delta[0] ) / smooth;
		delta[1] = Cheat_NormalizeAngle( delta[1] ) / smooth;
		VectorAdd( viewAngles, delta, cmd->viewangles );
	}
	if( !Cheat_On( &cheat_aim_silent ) && !Cheat_On( &cheat_aim_rage )) VectorCopy( cmd->viewangles, cl.viewangles );
}

static void Cheat_DrawAimCircle( void )
{
	if( !Cheat_On( &cheat_aim_circle ) || !ref.dllFuncs.FillRGBA || refState.width <= 0 || refState.height <= 0 )
		return;
	{
		float radius = (float)Q_min( refState.width, refState.height ) * Cheat_Value( &cheat_aim_fov, 30.0f ) / 180.0f;
		int seg;
		for( seg = 0; seg < 48; ++seg )
		{
			float a = (float)seg * 6.2831853f / 48.0f;
			int px = refState.width / 2 + (int)( cosf( a ) * radius );
			int py = refState.height / 2 + (int)( sinf( a ) * radius );
			Cheat_Fill( px, py, 2, 2, 90, 170, 255, 210 );
		}
	}
}

void Cheat_Draw( void )
{
	Cheat_DrawESP();
	Cheat_DrawAimCircle();
	Cheat_MenuDraw();
}

static void Cheat_On_f( void )
{
	Cvar_SetValue( "cheat_esp", 1.0f );
	Cvar_SetValue( "cheat_aimbot", 1.0f );
	Cvar_SetValue( "cheat_norecoil", 1.0f );
}

static void Cheat_Off_f( void )
{
	Cvar_SetValue( "cheat_esp", 0.0f );
	Cvar_SetValue( "cheat_aimbot", 0.0f );
	Cvar_SetValue( "cheat_norecoil", 0.0f );
}

void Cheat_Init( void )
{
	Cvar_RegisterVariable( &cheat_esp );
	Cvar_RegisterVariable( &cheat_esp_box );
	Cvar_RegisterVariable( &cheat_esp_team );
	Cvar_RegisterVariable( &cheat_esp_name );
	Cvar_RegisterVariable( &cheat_esp_dist );
	Cvar_RegisterVariable( &cheat_esp_lines );
	Cvar_RegisterVariable( &cheat_esp_head );
	Cvar_RegisterVariable( &cheat_esp_vis );
	Cvar_RegisterVariable( &cheat_esp_visible_only );
	Cvar_RegisterVariable( &cheat_aimbot );
	Cvar_RegisterVariable( &cheat_aim_fov );
	Cvar_RegisterVariable( &cheat_aim_smooth );
	Cvar_RegisterVariable( &cheat_aim_visible );
	Cvar_RegisterVariable( &cheat_aim_silent );
	Cvar_RegisterVariable( &cheat_aim_always );
	Cvar_RegisterVariable( &cheat_aim_headz );
	Cvar_RegisterVariable( &cheat_aim_bone );
	Cvar_RegisterVariable( &cheat_aim_target );
	Cvar_RegisterVariable( &cheat_aim_predict );
	Cvar_RegisterVariable( &cheat_aim_lead );
	Cvar_RegisterVariable( &cheat_aim_rage );
	Cvar_RegisterVariable( &cheat_aim_circle );
	Cvar_RegisterVariable( &cheat_norecoil );
	Cmd_AddCommand( "cheat_on", Cheat_On_f, "enable ESP, aim assist and recoil compensation" );
	Cmd_AddCommand( "cheat_off", Cheat_Off_f, "disable ESP, aim assist and recoil compensation" );
	Cmd_AddCommand( "z0h1xx3d", Cheat_MenuOpen_f, "open or close the z0h1xx3D engine menu" );
}
