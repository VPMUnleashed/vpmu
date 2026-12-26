// license:BSD-3-Clause

// pinproc.cp314-win_amd64.pyd's start: Python 3 calls PyInit_pinproc, which runs pypinproc's own initpinproc()
// (pinproc3.h names Python 2's Py_InitModule as vpmu_pinproc_module) and returns the module that made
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

extern "C" __declspec(dllexport) PyObject *PyInit_pinproc(void)
{
	module = nullptr;
	initpinproc();
	if (module && PyErr_Occurred()) Py_CLEAR(module);
	return module;
}
