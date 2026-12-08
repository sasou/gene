/*
 +----------------------------------------------------------------------+
 | gene                                                                 |
 +----------------------------------------------------------------------+
 | This source file is subject to version 3.01 of the PHP license,      |
 | that is bundled with this package in the file LICENSE, and is        |
 | available through the world-wide-web at the following url:           |
 | http://www.php.net/license/3_01.txt                                  |
 | If you did not receive a copy of the PHP license and are unable to   |
 | obtain it through the world-wide-web, please send a note to          |
 | license@php.net so we can mail you a copy immediately.               |
 +----------------------------------------------------------------------+
 | Author: Sasou  <zohocodes@outlook.com> web:www.1xm.net             |
 +----------------------------------------------------------------------+
 */

#ifndef GENE_APPLICATION_H
#define GENE_APPLICATION_H
#define GENE_APPLICATION_INSTANCE "instance"
#define GENE_APPLICATION_SAFE "safe"
#define GENE_APPLICATION_WEBSCAN_ENABLED "webscanEnabled"
#define GENE_APPLICATION_WEBSCAN_CONFIG "webscanConfig"
#define GENE_APPLICATION_WEBSCAN_CALLBACK "webscanCallback"
#define GENE_APPLICATION_REQUEST_ID_CONFIG "requestIdConfig"

#define GENE_WORKER_READY_WAIT_INTERVAL_US 1000
#define GENE_WORKER_READY_WAIT_INTERVAL_MAX_US 50000
#define GENE_WORKER_READY_WAIT_MAX_US      5000000

extern zend_class_entry *gene_application_ce;

void load_file(char *key, size_t key_len,char *php_script, zend_long validity);
zend_long gene_file_modified(char *file, zend_long ctime);
int gene_ini_router();
void gene_router_set_uri(zval **leaf);

GENE_MINIT_FUNCTION (application);

#endif
