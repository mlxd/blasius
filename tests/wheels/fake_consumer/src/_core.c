/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file _core.c
 * @brief The fake Consumer's extension module: three calls through the libblasius it was linked
 *        against.
 *
 *   version()  blasius_version()
 *   ddot()     cblas_ddot of (1,2,3).(4,5,6) = 32, which loads the Shipped baseline
 *   library()  the path of the libblasius instance this module is bound to
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* dladdr */
#endif
#define Py_LIMITED_API 0x030C0000
#include <Python.h>
#include <dlfcn.h>

#include <blasius/blasius.h>

static PyObject* fc_version(PyObject* self, PyObject* unused) {
    (void)self;
    (void)unused;
    return PyUnicode_FromString(blasius_version());
}

static PyObject* fc_ddot(PyObject* self, PyObject* unused) {
    (void)self;
    (void)unused;
    const double x[3] = {1.0, 2.0, 3.0};
    const double y[3] = {4.0, 5.0, 6.0};
    return PyFloat_FromDouble(cblas_ddot(3, x, 1, y, 1));
}

static PyObject* fc_library(PyObject* self, PyObject* unused) {
    (void)self;
    (void)unused;
    Dl_info info;
    /* The address this module resolved blasius_version to: inside its libblasius. */
    if (dladdr((void*)&blasius_version, &info) == 0 || info.dli_fname == NULL) {
        PyErr_SetString(PyExc_RuntimeError, "dladdr found no library for blasius_version");
        return NULL;
    }
    return PyUnicode_FromString(info.dli_fname);
}

static PyMethodDef fc_methods[] = {
    {"version", fc_version, METH_NOARGS, "blasius_version() through this module's libblasius."},
    {"ddot",    fc_ddot,    METH_NOARGS, "cblas_ddot of (1,2,3).(4,5,6) through BLASius."     },
    {"library", fc_library, METH_NOARGS, "Path of the libblasius this module is bound to."    },
    {NULL,      NULL,       0,           NULL                                                 },
};

static struct PyModuleDef fc_module = {
    PyModuleDef_HEAD_INIT, "_core", "Test-only Consumer of libblasius.", -1, fc_methods, NULL, NULL, NULL, NULL,
};

PyMODINIT_FUNC PyInit__core(void) { return PyModule_Create(&fc_module); }
