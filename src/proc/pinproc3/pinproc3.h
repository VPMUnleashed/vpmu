// license:BSD-3-Clause

// pinproc3.h (C and C++): pypinproc's source (preble/pypinproc 9f6c0d7, written for Python 2's C API) built for Python 3:
// what it calls that Python 3 names otherwise. cmake/proc.cmake includes this before each of its C++ files (/FI)
// for pinproc.cp314-win_amd64.pyd, a Python 3 game's module (pinproc3.cpp starts it); the lines no name can stand
// in for (its types' heads) it writes as Python 3 does, in a copy of those files
#pragma once

#include <Python.h>

// its strings: the machine's type name and a switch's or driver's name (str), a DMD frame's bytes (bytes)
static inline int vpmu_pinproc_is_string(PyObject *o)
{
	return PyUnicode_Check(o) || PyBytes_Check(o);
}
static inline char *vpmu_pinproc_string(PyObject *o)
{
	return PyBytes_Check(o) ? PyBytes_AsString(o) : (char *)PyUnicode_AsUTF8(o);
}
static inline Py_ssize_t vpmu_pinproc_string_size(PyObject *o)
{
	if (PyBytes_Check(o)) return PyBytes_Size(o);
	Py_ssize_t n = -1;
	return PyUnicode_AsUTF8AndSize(o, &n) ? n : -1;
}
#define PyString_Check vpmu_pinproc_is_string
#define PyString_AsString vpmu_pinproc_string
#define PyString_Size vpmu_pinproc_string_size
#define PyString_FromStringAndSize PyBytes_FromStringAndSize   // a DMD frame
#define PyInt_Check PyLong_Check
#define PyInt_AsLong PyLong_AsLong
#define PyInt_FromString PyLong_FromString

// the module: its initpinproc() makes it with Py_InitModule and returns nothing, as Python 2's start does; Python 3
// calls PyInit_pinproc (pinproc3.cpp), which runs it and returns the module
#undef PyMODINIT_FUNC
#ifdef __cplusplus
#define PyMODINIT_FUNC extern "C" void
extern "C" PyObject *vpmu_pinproc_module(const char *name, PyMethodDef *methods);
#else
#define PyMODINIT_FUNC void
PyObject *vpmu_pinproc_module(const char *name, PyMethodDef *methods);
#endif
#define Py_InitModule vpmu_pinproc_module
