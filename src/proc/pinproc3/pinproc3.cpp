// license:BSD-3-Clause

// The start of pinproc for Python 3 (pinproc.cp314-win_amd64.pyd; Linux: pinproc.cpython-314-x86_64-linux-gnu.so).
// Python 3 calls PyInit_pinproc, which runs pypinproc's own initpinproc() (pinproc3.h names Python 2's Py_InitModule
// as vpmu_pinproc_module) and returns the module that made
#include "pinproc3.h"

extern "C" void initpinproc();

namespace {
PyModuleDef module_def = { PyModuleDef_HEAD_INIT, nullptr, nullptr, -1, nullptr };
PyObject *module = nullptr;
}

extern "C" PyObject *vpmu_pinproc_module(const char *name, PyMethodDef *methods)
{
	module_def.m_name = name;
	module_def.m_methods = methods;
	module = PyModule_Create(&module_def);
	return module;
}

#ifdef _WIN32
#define VPMU_PINPROC3_EXPORT __declspec(dllexport)
#else
#define VPMU_PINPROC3_EXPORT __attribute__((visibility("default")))   // the library is built with hidden symbols
#endif

extern "C" VPMU_PINPROC3_EXPORT PyObject *PyInit_pinproc(void)
{
	module = nullptr;
	initpinproc();
	if (module && PyErr_Occurred()) Py_CLEAR(module);
	return module;
}
