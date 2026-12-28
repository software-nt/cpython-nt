/* Included by the legacy build in Tk 8.5's tkTextDisp.c. */

static void
SyncLineMetrics(TkText *textPtr)
{
    TextDInfo *dInfoPtr = textPtr->dInfoPtr;

    if (!dInfoPtr->metricsPending) {
	return;
    }
    if (dInfoPtr->lineUpdateTimer != NULL) {
	Tcl_DeleteTimerHandler(dInfoPtr->lineUpdateTimer);
	dInfoPtr->lineUpdateTimer = NULL;
	textPtr->refCount--;
    }
    dInfoPtr->metricEpoch = -1;
    dInfoPtr->metricsPending = 0;
    TkTextUpdateLineMetrics(textPtr, 0,
	    TkBTreeNumLines(textPtr->sharedTextPtr->tree, textPtr), -1);
}

static void
TextSyncCallback(ClientData clientData)
{
    TkText *textPtr = (TkText *) clientData;
    TextDInfo *dInfoPtr = textPtr->dInfoPtr;
    Tcl_Interp *interp = textPtr->interp;
    Tcl_Obj *command = dInfoPtr->syncCommand;

    /* A metric update scheduled before this idle call will queue it again. */
    if (command == NULL || dInfoPtr->lineUpdateTimer != NULL) {
	return;
    }
    dInfoPtr->syncCommand = NULL;
    textPtr->refCount++;
    Tcl_Preserve(interp);
    SyncLineMetrics(textPtr);
    if (!(textPtr->flags & DESTROYED) && !Tcl_InterpDeleted(interp)
	    && Tcl_EvalObjEx(interp, command, TCL_EVAL_GLOBAL) != TCL_OK) {
	Tcl_BackgroundError(interp);
    }
    Tcl_DecrRefCount(command);
    Tcl_Release(interp);
    if (--textPtr->refCount == 0) {
	ckfree((char *) textPtr);
    }
}

static void
QueueTextSyncCallback(TkText *textPtr)
{
    TextDInfo *dInfoPtr = textPtr->dInfoPtr;

    if (dInfoPtr->syncCommand != NULL && dInfoPtr->lineUpdateTimer == NULL) {
	Tcl_CancelIdleCall(TextSyncCallback, (ClientData) textPtr);
	Tcl_DoWhenIdle(TextSyncCallback, (ClientData) textPtr);
    }
}

static void
CancelTextSyncCallback(TkText *textPtr)
{
    Tcl_Obj *command = textPtr->dInfoPtr->syncCommand;

    if (command != NULL) {
	Tcl_CancelIdleCall(TextSyncCallback, (ClientData) textPtr);
	textPtr->dInfoPtr->syncCommand = NULL;
	Tcl_DecrRefCount(command);
    }
}

int
TkTextSyncCmd(TkText *textPtr, Tcl_Interp *interp, int objc,
	Tcl_Obj *const objv[], int query)
{
    TextDInfo *dInfoPtr = textPtr->dInfoPtr;
    static const char *const options[] = {"-command", NULL};
    int option;

    if (query) {
	if (objc != 2) {
	    Tcl_WrongNumArgs(interp, 2, objv, NULL);
	    return TCL_ERROR;
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(dInfoPtr->metricsPending));
	return TCL_OK;
    }

    if (objc == 2) {
	CancelTextSyncCallback(textPtr);
	SyncLineMetrics(textPtr);
	return TCL_OK;
    }
    if (objc != 4) {
	Tcl_WrongNumArgs(interp, 2, objv, "?-command command?");
	return TCL_ERROR;
    }
    if (Tcl_GetIndexFromObj(interp, objv[2], options, "option", 0,
	    &option) != TCL_OK) {
	return TCL_ERROR;
    }
    CancelTextSyncCallback(textPtr);
    dInfoPtr->syncCommand = objv[3];
    Tcl_IncrRefCount(dInfoPtr->syncCommand);
    QueueTextSyncCallback(textPtr);
    return TCL_OK;
}
