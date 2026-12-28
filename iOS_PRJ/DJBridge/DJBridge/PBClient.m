// All traffic is handled by Foundation. Python sees a fixed, bundled module
// and data only, never user-provided code, filesystem paths or an import URL.
#import <Python/Python.h>
#import "../Account/PBClient.h"
static PyObject *step;
static BOOL appendPath(PyConfig *config, NSString *path) {
    wchar_t *w = Py_DecodeLocale(path.fileSystemRepresentation, NULL);
    if (!w) return NO;
    PyStatus status = PyWideStringList_Append(&config->module_search_paths, w);
    PyMem_RawFree(w);
    return !PyStatus_Exception(status);
}
static void initializeClient(void) {
    PyPreConfig pre;
    PyPreConfig_InitIsolatedConfig(&pre);
    pre.utf8_mode = 1;
    if (PyStatus_Exception(Py_PreInitialize(&pre))) return;
    PyConfig config;
    PyConfig_InitIsolatedConfig(&config);
    config.write_bytecode = 0;
    config.site_import = 0;
    config.install_signal_handlers = 0;
    config.module_search_paths_set = 1;
    NSString *home = [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"python"];
    NSString *lib = [home stringByAppendingPathComponent:@"lib/python3.13"];
    BOOL ready = !PyStatus_Exception(PyConfig_SetBytesString(&config, &config.home, home.fileSystemRepresentation)) &&
        appendPath(&config, lib) && appendPath(&config, [lib stringByAppendingPathComponent:@"lib-dynload"]) &&
        !PyStatus_Exception(Py_InitializeFromConfig(&config));
    PyConfig_Clear(&config);
    if (!ready) return;
    PyObject *flow = PyImport_ImportModule("flow");
    if (flow) step = PyObject_GetAttrString(flow, "step");
    Py_XDECREF(flow);
    PyErr_Clear();
    PyEval_SaveThread();
}
NSData *PBStep(NSData *input) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{ initializeClient(); });
    if (!step || input.length > 5000000) return nil;
    PyGILState_STATE g = PyGILState_Ensure();
    PyObject *data = PyBytes_FromStringAndSize(input.bytes, input.length);
    PyObject *output = data ? PyObject_CallOneArg(step,data) : NULL;
    NSData *result = nil;
    if (output && PyBytes_Check(output)) {
        result = [NSData dataWithBytes:PyBytes_AS_STRING(output) length:PyBytes_GET_SIZE(output)];
    }
    Py_XDECREF(output);
    Py_XDECREF(data);
    PyErr_Clear();
    PyGILState_Release(g);
    return result;
}
