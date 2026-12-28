/* Included by the legacy build in Tk 8.5's tkWinDialog.c. */

#include "tkFont.h"
#include <stddef.h>

enum FontChooserOption {
    FC_PARENT, FC_TITLE, FC_FONT, FC_COMMAND, FC_VISIBLE
};
static const char *const fontChooserOptions[] = {
    "-parent", "-title", "-font", "-command", "-visible", NULL
};
static const char fontChooserKey[] = "tk85FontChooser";

typedef struct {
    Tcl_Obj *options[FC_VISIBLE];
    HWND window;
    int active;
} FontChooserState;

typedef struct {
    FontChooserState *state;
    Tcl_Interp *interp;
    Tk_Window parent;
    int wide;
    int dpi;
} FontChooserDialog;

static void
DeleteFontChooser(ClientData clientData, Tcl_Interp *interp)
{
    FontChooserState *state = (FontChooserState *) clientData;
    int i;

    for (i = 0; i < FC_VISIBLE; i++) {
	if (state->options[i] != NULL) {
	    Tcl_DecrRefCount(state->options[i]);
	}
    }
    ckfree((char *) state);
}

static Tcl_Obj *
FontChooserOption(FontChooserState *state, Tk_Window mainWindow, int index)
{
    if (index == FC_VISIBLE) {
	return Tcl_NewBooleanObj(state->window != NULL);
    }
    if (state->options[index] != NULL) {
	return state->options[index];
    }
    if (index == FC_PARENT) {
	return Tcl_NewStringObj(Tk_PathName(mainWindow), -1);
    }
    return Tcl_NewObj();
}

static int
ConfigureFontChooser(FontChooserState *state, Tk_Window mainWindow,
	Tcl_Interp *interp, int objc, Tcl_Obj *const objv[])
{
    Tcl_Obj *changes[FC_VISIBLE] = {NULL};
    int i, index;

    if (objc == 3) {
	Tcl_Obj *result = Tcl_NewListObj(0, NULL);
	for (i = 0; i <= FC_VISIBLE; i++) {
	    Tcl_ListObjAppendElement(interp, result,
		    Tcl_NewStringObj(fontChooserOptions[i], -1));
	    Tcl_ListObjAppendElement(interp, result,
		    FontChooserOption(state, mainWindow, i));
	}
	Tcl_SetObjResult(interp, result);
	return TCL_OK;
    }
    if (objc == 4) {
	if (Tcl_GetIndexFromObj(interp, objv[3], fontChooserOptions,
		"option", 0, &index) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_SetObjResult(interp, FontChooserOption(state, mainWindow, index));
	return TCL_OK;
    }
    if ((objc - 3) % 2) {
	Tcl_WrongNumArgs(interp, 3, objv, "?-option? ?value ...?");
	return TCL_ERROR;
    }
    for (i = 3; i < objc; i += 2) {
	Tcl_Obj *value = objv[i + 1];
	const char *string = Tcl_GetString(value);
	if (Tcl_GetIndexFromObj(interp, objv[i], fontChooserOptions,
		"option", 0, &index) != TCL_OK) {
	    return TCL_ERROR;
	}
	if (index == FC_VISIBLE) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj("-visible is read-only", -1));
	    return TCL_ERROR;
	}
	if (index == FC_PARENT && *string != '\0'
		&& Tk_NameToWindow(interp, string, mainWindow) == NULL) {
	    return TCL_ERROR;
	}
	if (index == FC_COMMAND) {
	    int length;
	    if (Tcl_ListObjLength(interp, value, &length) != TCL_OK) {
		return TCL_ERROR;
	    }
	}
	changes[index] = value;
    }
    for (i = 0; i < FC_VISIBLE; i++) {
	Tcl_Obj *value = changes[i];

	if (value == NULL) {
	    continue;
	}
	if (state->options[i] != NULL) {
	    Tcl_DecrRefCount(state->options[i]);
	}
	state->options[i] = NULL;
	if (*Tcl_GetString(value) != '\0') {
	    state->options[i] = value;
	    Tcl_IncrRefCount(value);
	}
    }
    return TCL_OK;
}

static void
FontChooserEvent(FontChooserDialog *dialog, const char *name)
{
    XEvent event;
    XVirtualEvent *virtualEvent = (XVirtualEvent *) &event;
    Window window = Tk_WindowId(dialog->parent);

    if (window == None || Tcl_InterpDeleted(dialog->interp)) {
	return;
    }
    memset(&event, 0, sizeof(event));
    virtualEvent->type = VirtualEvent;
    virtualEvent->display = Tk_Display(dialog->parent);
    virtualEvent->event = window;
    virtualEvent->name = Tk_GetUid(name);
    Tk_QueueWindowEvent(&event, TCL_QUEUE_TAIL);
}

static void
FontChooserSelected(FontChooserDialog *dialog, Tcl_Obj *family,
	const LOGFONTA *font, int size)
{
    Tcl_Interp *interp = dialog->interp;
    Tcl_Obj *prefix = dialog->state->options[FC_COMMAND];
    Tcl_Obj *spec = Tcl_NewListObj(0, NULL);

    Tcl_IncrRefCount(spec);
    Tcl_ListObjAppendElement(interp, spec, family);
    Tcl_ListObjAppendElement(interp, spec, Tcl_NewIntObj(size));
    if (font->lfWeight >= FW_BOLD) {
	Tcl_ListObjAppendElement(interp, spec, Tcl_NewStringObj("bold", -1));
    }
    if (font->lfItalic) {
	Tcl_ListObjAppendElement(interp, spec, Tcl_NewStringObj("italic", -1));
    }
    if (font->lfUnderline) {
	Tcl_ListObjAppendElement(interp, spec, Tcl_NewStringObj("underline", -1));
    }
    if (font->lfStrikeOut) {
	Tcl_ListObjAppendElement(interp, spec, Tcl_NewStringObj("overstrike", -1));
    }
    if (prefix != NULL && !Tcl_InterpDeleted(interp)) {
	Tcl_Obj *command = Tcl_DuplicateObj(prefix);
	Tcl_SavedResult saved;

	Tcl_SaveResult(interp, &saved);
	Tcl_IncrRefCount(command);
	Tcl_ListObjAppendElement(interp, command, spec);
	if (Tcl_EvalObjEx(interp, command, TCL_EVAL_GLOBAL) != TCL_OK) {
	    Tcl_BackgroundError(interp);
	}
	Tcl_DecrRefCount(command);
	Tcl_RestoreResult(interp, &saved);
    }
    Tcl_DecrRefCount(spec);
    FontChooserEvent(dialog, "TkFontchooserFontChanged");
}

static void
FontChooserResult(FontChooserDialog *dialog, const LOGFONTA *ansi,
	const LOGFONTW *wide, int size)
{
    Tcl_Obj *family;
    LOGFONTA attributes;
    Tcl_DString utf;

    if (dialog->wide) {
	family = Tcl_NewUnicodeObj((const Tcl_UniChar *) wide->lfFaceName, -1);
	memcpy(&attributes, wide, offsetof(LOGFONTA, lfFaceName));
    } else {
	Tcl_ExternalToUtfDString(NULL, ansi->lfFaceName, -1, &utf);
	family = Tcl_NewStringObj(Tcl_DStringValue(&utf), Tcl_DStringLength(&utf));
	Tcl_DStringFree(&utf);
	attributes = *ansi;
    }
    if (size == 0) {
	size = MulDiv(abs(attributes.lfHeight), 72, dialog->dpi);
    }
    FontChooserSelected(dialog, family, &attributes, size > 0 ? size : 1);
}

static UINT_PTR CALLBACK
FontChooserHook(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    FontChooserDialog *dialog;

    if (message == WM_INITDIALOG && lParam != 0) {
	INT_PTR data;
	Tcl_Obj *title;

	/* Both Win32 dialog structures have the same lCustData layout. */
	memcpy(&data, (const char *) lParam + offsetof(CHOOSEFONTA, lCustData),
		sizeof(data));
	dialog = (FontChooserDialog *) data;
	SetPropA(window, fontChooserKey, (HANDLE) dialog);
	dialog->state->window = window;
	title = dialog->state->options[FC_TITLE];
	if (title != NULL) {
	    Tcl_IncrRefCount(title);
	    if (dialog->wide) {
		SetWindowTextW(window, (const WCHAR *) Tcl_GetUnicode(title));
	    } else {
		Tcl_DString external;
		Tcl_UtfToExternalDString(NULL, Tcl_GetString(title), -1, &external);
		SetWindowTextA(window, Tcl_DStringValue(&external));
		Tcl_DStringFree(&external);
	    }
	    Tcl_DecrRefCount(title);
	}
	FontChooserEvent(dialog, "TkFontchooserVisibility");
	return 0;
    }
    dialog = (FontChooserDialog *) GetPropA(window, fontChooserKey);
    if (dialog != NULL && message == WM_DESTROY) {
	RemovePropA(window, fontChooserKey);
	dialog->state->window = NULL;
	FontChooserEvent(dialog, "TkFontchooserVisibility");
    } else if (dialog != NULL && message == WM_COMMAND && LOWORD(wParam) == psh3) {
	LOGFONTA ansi = {0};
	LOGFONTW wide = {0};
	LPARAM font = dialog->wide ? (LPARAM) &wide : (LPARAM) &ansi;
	SendMessageA(window, WM_CHOOSEFONT_GETLOGFONT, 0, font);
	FontChooserResult(dialog, &ansi, &wide, 0);
	return 1;
    }
    return 0;
}

static int
ShowFontChooser(FontChooserState *state, Tk_Window mainWindow,
	Tcl_Interp *interp)
{
    typedef BOOL (WINAPI *WideChooser)(LPCHOOSEFONTW);
    Tk_Window parent = mainWindow;
    HWND owner;
    HDC dc;
    WideChooser chooseWide = NULL;
    FontChooserDialog dialog;
    LOGFONTA ansi = {0};
    LOGFONTW wide = {0};
    DWORD flags = CF_SCREENFONTS | CF_ENABLEHOOK | CF_EFFECTS;
    DWORD error;
    int oldMode, size, selected, ownerEnabled;

    if (state->active) {
	return TCL_OK;
    }
    if (state->options[FC_PARENT] != NULL) {
	parent = Tk_NameToWindow(interp, Tcl_GetString(state->options[FC_PARENT]),
		mainWindow);
	if (parent == NULL) {
	    return TCL_ERROR;
	}
    }
    Tk_MakeWindowExist(parent);
    owner = Tk_GetHWND(Tk_WindowId(parent));
    ownerEnabled = IsWindowEnabled(owner);
    dc = GetDC(owner);
    dialog.dpi = dc == NULL ? 96 : GetDeviceCaps(dc, LOGPIXELSY);
    if (dc != NULL) {
	ReleaseDC(owner, dc);
    }
    if (!(GetVersion() & 0x80000000UL)) {
	chooseWide = (WideChooser) GetProcAddress(
		GetModuleHandleA("comdlg32.dll"), "ChooseFontW");
    }
    dialog.wide = chooseWide != NULL;
    dialog.interp = interp;
    dialog.state = state;
    dialog.parent = parent;
    ansi.lfCharSet = DEFAULT_CHARSET;
    if (state->options[FC_FONT] != NULL) {
	Tk_Font font = Tk_AllocFontFromObj(interp, parent, state->options[FC_FONT]);
	const TkFontAttributes *attr;
	Tcl_DString face;

	if (font == NULL) {
	    return TCL_ERROR;
	}
	attr = &((TkFont *) font)->fa;
	ansi.lfHeight = -MulDiv(TkFontGetPoints(parent, attr->size), dialog.dpi, 72);
	ansi.lfWeight = attr->weight == TK_FW_BOLD ? FW_BOLD : FW_NORMAL;
	ansi.lfItalic = attr->slant != TK_FS_ROMAN;
	ansi.lfUnderline = attr->underline;
	ansi.lfStrikeOut = attr->overstrike;
	if (attr->family != NULL) {
	    Tcl_DStringInit(&face);
	    if (dialog.wide) {
		const Tcl_UniChar *name = Tcl_UtfToUniCharDString(attr->family, -1, &face);
		wcsncpy(wide.lfFaceName, (const WCHAR *) name, LF_FACESIZE - 1);
	    } else {
		const char *name = Tcl_UtfToExternalDString(NULL, attr->family, -1, &face);
		strncpy(ansi.lfFaceName, name, LF_FACESIZE - 1);
	    }
	    Tcl_DStringFree(&face);
	}
	Tk_FreeFont(font);
	flags |= CF_INITTOLOGFONTSTRUCT;
    }
    if (state->options[FC_COMMAND] != NULL) {
	flags |= CF_APPLY;
    }
    state->active = 1;
    Tcl_Preserve(interp);
    Tcl_Preserve(parent);
    oldMode = Tcl_SetServiceMode(TCL_SERVICE_ALL);
    if (dialog.wide) {
	CHOOSEFONTW cf = {.lStructSize = sizeof(cf), .hwndOwner = owner,
		.lpLogFont = &wide, .Flags = flags, .lpfnHook = FontChooserHook,
		.lCustData = (LPARAM) &dialog};
	memcpy(&wide, &ansi, offsetof(LOGFONTW, lfFaceName));
	selected = chooseWide(&cf);
	size = cf.iPointSize;
    } else {
	CHOOSEFONTA cf = {.lStructSize = sizeof(cf), .hwndOwner = owner,
		.lpLogFont = &ansi, .Flags = flags, .lpfnHook = FontChooserHook,
		.lCustData = (LPARAM) &dialog};
	selected = ChooseFontA(&cf);
	size = cf.iPointSize;
    }
    error = selected ? 0 : CommDlgExtendedError();
    Tcl_SetServiceMode(oldMode);
    if (ownerEnabled && IsWindow(owner)) {
	EnableWindow(owner, TRUE);
    }
    state->window = NULL;
    state->active = 0;
    if (selected && !Tcl_InterpDeleted(interp)) {
	FontChooserResult(&dialog, &ansi, &wide, (size + 5) / 10);
    }
    Tcl_Release(parent);
    if (error != 0 && !Tcl_InterpDeleted(interp)) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("could not choose a font (0x%lx)",
		(unsigned long) error));
    }
    Tcl_Release(interp);
    return error == 0 ? TCL_OK : TCL_ERROR;
}

int
TkFontChooserObjCmd(Tk_Window mainWindow, Tcl_Interp *interp,
	int objc, Tcl_Obj *const objv[])
{
    static const char *const commands[] = {"configure", "show", "hide", NULL};
    FontChooserState *state;
    int command;

    if (objc < 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "option ?arg ...?");
	return TCL_ERROR;
    }
    if (Tcl_GetIndexFromObj(interp, objv[2], commands, "option", 0,
	    &command) != TCL_OK) {
	return TCL_ERROR;
    }
    state = (FontChooserState *) Tcl_GetAssocData(interp, fontChooserKey, NULL);
    if (state == NULL) {
	state = (FontChooserState *) ckalloc(sizeof(*state));
	memset(state, 0, sizeof(*state));
	Tcl_SetAssocData(interp, fontChooserKey, DeleteFontChooser, state);
    }
    if (command == 0) {
	return ConfigureFontChooser(state, mainWindow, interp, objc, objv);
    }
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 3, objv, NULL);
	return TCL_ERROR;
    }
    if (command == 1) {
	return ShowFontChooser(state, mainWindow, interp);
    }
    if (state->window != NULL) {
	PostMessageA(state->window, WM_COMMAND, IDCANCEL, 0);
    }
    return TCL_OK;
}
