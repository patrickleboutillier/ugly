/*
 * The host's side of attach mode for Python (conformance.h,
 * UGLY_TEST_ATTACH): the test starts Python itself before the language
 * loads, as a program with Python embedded would, and finalizes it at the
 * end; the plugin attaches to it (its __main__) in between. One Python per
 * process: every "interpreter" here is that one.
 */
#include <Python.h>

static PyThreadState *attach_main ;


/* Before the language loads: the host's Python, with the GIL released as a host does around its other work. */
T_FN void attach_start(void){
	if (! Py_IsInitialized()){
		Py_InitializeEx(0) ;
		attach_main = PyEval_SaveThread() ;
	}
}


/*
 * After the language is unloaded: the host finalizes its Python, which frees
 * what it still held of UGLY. Not under valgrind (UGLY_TEST_KEEP_PYTHON, from
 * the setups): CPython 3.12's Py_FinalizeEx leaves blocks of its own
 * unreachable, where a Python that was never finalized leaves them reachable.
 */
T_FN void attach_stop(void){
	const char *keep = getenv("UGLY_TEST_KEEP_PYTHON") ;
	if ((attach_main != NULL)&&((keep == NULL)||(*keep == '\0'))){
		PyEval_RestoreThread(attach_main) ;
		attach_main = NULL ;
		if (Py_FinalizeEx() != 0){
			diag("Py_FinalizeEx failed") ;
			t_failed++ ;
		}
	}
}


T_FN void *attach_new(void){
	PyGILState_STATE gil = PyGILState_Ensure() ;
	PyObject *main = PyImport_AddModule("__main__") ;     /* borrowed */
	PyGILState_Release(gil) ;
	return main ;
}


T_FN void attach_free(void *native){
	(void)native ;
}


/* Runs code in the host's __main__, outside UGLY: 1 if it ran, 0 if it raised (the message in msg). */
T_FN int attach_run(void *native, const char *code, char *msg, size_t size){
	PyGILState_STATE gil = PyGILState_Ensure() ;
	PyObject *globals = PyModule_GetDict(native) ;     /* borrowed */
	PyObject *v = PyRun_String(code, Py_file_input, globals, globals) ;
	int ran = (v != NULL) ;
	if (! ran){
		PyObject *type, *value, *tb ;
		PyErr_Fetch(&type, &value, &tb) ;
		PyObject *s = (value != NULL ? PyObject_Str(value) : NULL) ;
		const char *m = (s != NULL ? PyUnicode_AsUTF8(s) : NULL) ;
		snprintf(msg, size, "%s: %s", (type != NULL ? ((PyTypeObject *)type)->tp_name : "?"), m ? m : "?") ;
		Py_XDECREF(s) ;
		Py_XDECREF(type) ;
		Py_XDECREF(value) ;
		Py_XDECREF(tb) ;
		PyErr_Clear() ;
	}
	Py_XDECREF(v) ;
	PyGILState_Release(gil) ;
	return ran ;
}


T_FN int attach_settled(void *native){
	(void)native ;
	return 1 ;
}


T_FN void attach_more(ugly_ctx *ctx, ugly_lang *lang, void *native){
	(void)ctx ; (void)lang ; (void)native ;
}


/* The host's code for tests/attach.c. A second runtime is the core's to refuse: Python has one. */
#define A_BEFORE "before = 41\ndef double(x): return 2 * x"
#define A_SEES "before + 1"
#define A_USE "import ugly\nafter = answer()"
#define A_AFTER "after"
#define A_TWICE UGLY_ERR_NOT_SUPPORTED
#define A_CHECK "assert double(before) == 82 and after == 42"
#define A_REFUSED "answer()", "ugly.eval('lua', '1')", "ugly.module('lua', 'string')", "ugly.language(answer)"
#define A_STILL "assert isinstance(answer, ugly.Proxy)"
#define A_AFTER_DOUBLED "double(after)"
#define A_AGAIN "assert answer() == 42"
