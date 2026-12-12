// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The part of the documented Firebird client API (the "ISC" C API of fbclient) that the Firebird
/// back end uses. dc_db loads fbclient when the program runs, so the build does not need the
/// Firebird headers or an import library. The types, numbers and function signatures agree with
/// the public ibase.h of Firebird 3 and later. Internal to dc_db.

#include <deckcast/base/types.hpp>

#include <cstdint>

namespace dc::db::detail::fb {

#if defined(_WIN32)
#define DC_FB_API __stdcall
#else
#define DC_FB_API
#endif

using ISC_STATUS = std::intptr_t;  ///< One item of a status vector.
using ISC_LONG = s32;              ///< A 32-bit signed integer.
using ISC_ULONG = u32;             ///< A 32-bit unsigned integer.
using ISC_SHORT = s16;             ///< A 16-bit signed integer.
using ISC_USHORT = u16;            ///< A 16-bit unsigned integer.
using ISC_DATE = s32;              ///< Days since 17 November 1858.
using ISC_TIME = u32;              ///< Time of day in units of 100 microseconds.

#if defined(_LP64) || defined(__LP64__) || defined(__arch64__) || defined(_WIN64)
using Handle = unsigned int;  ///< A handle of an attachment, transaction, statement or BLOB.
#else
using Handle = void*;  ///< A handle of an attachment, transaction, statement or BLOB.
#endif

constexpr int status_length = 20;  ///< The number of items in a status vector.

/// The ID of a BLOB.
struct ISC_QUAD {
    ISC_LONG high;  ///< The high part.
    ISC_ULONG low;  ///< The low part.
};

/// A date and a time of day.
struct ISC_TIMESTAMP {
    ISC_DATE date;  ///< The date.
    ISC_TIME time;  ///< The time of day.
};

/// One column or parameter of an XSQLDA.
struct XSQLVAR {
    ISC_SHORT sqltype;           ///< The data type. Bit 0 tells that NULL is possible.
    ISC_SHORT sqlscale;          ///< The scale of an exact number: the value is the integer times 10^scale.
    ISC_SHORT sqlsubtype;        ///< The BLOB subtype, or the character set of text.
    ISC_SHORT sqllen;            ///< The length of the data in bytes.
    char* sqldata;               ///< The data.
    ISC_SHORT* sqlind;           ///< The NULL indicator: -1 for NULL.
    ISC_SHORT sqlname_length;    ///< The length of the column name.
    char sqlname[32];            ///< The column name.
    ISC_SHORT relname_length;    ///< The length of the table name.
    char relname[32];            ///< The table name.
    ISC_SHORT ownname_length;    ///< The length of the owner name.
    char ownname[32];            ///< The owner name.
    ISC_SHORT aliasname_length;  ///< The length of the alias.
    char aliasname[32];          ///< The alias of the column.
};

/// The description of the columns or the parameters of a statement.
struct XSQLDA {
    ISC_SHORT version;  ///< sqlda_version1.
    char sqldaid[8];    ///< Not used.
    ISC_LONG sqldabc;   ///< Not used.
    ISC_SHORT sqln;     ///< The number of items in sqlvar.
    ISC_SHORT sqld;     ///< The number of columns or parameters of the statement.
    XSQLVAR sqlvar[1];  ///< The items. The real array has sqln items.
};

/// One database of a transaction, for isc_start_multiple().
struct TransactionBlock {
    Handle* database;  ///< The attachment.
    int tpb_length;    ///< The length of the transaction parameters.
    const char* tpb;   ///< The transaction parameters.
};

// Numbers from ibase.h.
constexpr unsigned short sqlda_version1 = 1;
constexpr unsigned short dialect_v6 = 3;
constexpr unsigned short dsql_close = 1;
constexpr unsigned short dsql_drop = 2;

constexpr int sql_text = 452;
constexpr int sql_varying = 448;
constexpr int sql_short = 500;
constexpr int sql_long = 496;
constexpr int sql_float = 482;
constexpr int sql_double = 480;
constexpr int sql_d_float = 530;
constexpr int sql_timestamp = 510;
constexpr int sql_blob = 520;
constexpr int sql_type_time = 560;
constexpr int sql_type_date = 570;
constexpr int sql_int64 = 580;
constexpr int sql_boolean = 32764;
constexpr int sql_null = 32766;

constexpr ISC_SHORT charset_octets = 1;  ///< The character set of binary text.
constexpr ISC_SHORT charset_utf8 = 4;    ///< The UTF-8 character set.
constexpr ISC_SHORT blob_text = 1;       ///< The BLOB subtype of text.

constexpr char dpb_version1 = 1;
constexpr char dpb_user_name = 28;
constexpr char dpb_password = 29;
constexpr char dpb_lc_ctype = 48;
constexpr char dpb_connect_timeout = 57;
constexpr char dpb_sql_dialect = 63;
constexpr char dpb_utf8_filename = 77;

constexpr char tpb_version3 = 3;
constexpr char tpb_concurrency = 2;
constexpr char tpb_wait = 6;
constexpr char tpb_read = 8;
constexpr char tpb_write = 9;
constexpr char tpb_read_committed = 15;
constexpr char tpb_rec_version = 17;
constexpr char tpb_lock_timeout = 21;

constexpr char info_end = 1;
constexpr char info_truncated = 2;
constexpr char info_req_insert_count = 14;
constexpr char info_req_update_count = 15;
constexpr char info_req_delete_count = 16;
constexpr char info_sql_stmt_type = 21;
constexpr char info_sql_records = 23;

constexpr int stmt_select = 1;
constexpr int stmt_exec_procedure = 8;
constexpr int stmt_select_for_update = 12;

constexpr ISC_STATUS fetch_end = 100;         ///< isc_dsql_fetch(): no more rows.
constexpr ISC_STATUS segment = 335544366;     ///< isc_get_segment(): a part of a segment.
constexpr ISC_STATUS segstr_eof = 335544367;  ///< isc_get_segment(): the end of the BLOB.

/// The functions of fbclient that the back end uses.
struct Api {
    /// Opens a connection to a database: isc_attach_database().
    ISC_STATUS(DC_FB_API* attach_database)(ISC_STATUS*, short, const char*, Handle*, short, const char*);
    /// Closes a connection: isc_detach_database().
    ISC_STATUS(DC_FB_API* detach_database)(ISC_STATUS*, Handle*);
    /// Starts a transaction: isc_start_multiple().
    ISC_STATUS(DC_FB_API* start_multiple)(ISC_STATUS*, Handle*, short, void*);
    /// Commits and ends a transaction: isc_commit_transaction().
    ISC_STATUS(DC_FB_API* commit_transaction)(ISC_STATUS*, Handle*);
    /// Commits and keeps the transaction and its cursors: isc_commit_retaining().
    ISC_STATUS(DC_FB_API* commit_retaining)(ISC_STATUS*, Handle*);
    /// Rolls back and ends a transaction: isc_rollback_transaction().
    ISC_STATUS(DC_FB_API* rollback_transaction)(ISC_STATUS*, Handle*);
    /// Rolls back and keeps the transaction and its cursors: isc_rollback_retaining().
    ISC_STATUS(DC_FB_API* rollback_retaining)(ISC_STATUS*, Handle*);
    /// Makes a statement handle: isc_dsql_allocate_statement().
    ISC_STATUS(DC_FB_API* dsql_allocate_statement)(ISC_STATUS*, Handle*, Handle*);
    /// Prepares a statement: isc_dsql_prepare().
    ISC_STATUS(DC_FB_API* dsql_prepare)
    (ISC_STATUS*, Handle*, Handle*, unsigned short, const char*, unsigned short, XSQLDA*);
    /// Describes the columns of a statement: isc_dsql_describe().
    ISC_STATUS(DC_FB_API* dsql_describe)(ISC_STATUS*, Handle*, unsigned short, XSQLDA*);
    /// Describes the parameters of a statement: isc_dsql_describe_bind().
    ISC_STATUS(DC_FB_API* dsql_describe_bind)(ISC_STATUS*, Handle*, unsigned short, XSQLDA*);
    /// Runs a statement: isc_dsql_execute().
    ISC_STATUS(DC_FB_API* dsql_execute)(ISC_STATUS*, Handle*, Handle*, unsigned short, const XSQLDA*);
    /// Runs a statement that gives one row: isc_dsql_execute2().
    ISC_STATUS(DC_FB_API* dsql_execute2)(ISC_STATUS*, Handle*, Handle*, unsigned short, const XSQLDA*, const XSQLDA*);
    /// Runs a statement without a handle: isc_dsql_execute_immediate().
    ISC_STATUS(DC_FB_API* dsql_execute_immediate)
    (ISC_STATUS*, Handle*, Handle*, unsigned short, const char*, unsigned short, const XSQLDA*);
    /// Reads the next row of a cursor: isc_dsql_fetch().
    ISC_STATUS(DC_FB_API* dsql_fetch)(ISC_STATUS*, Handle*, unsigned short, const XSQLDA*);
    /// Closes a cursor or drops a statement: isc_dsql_free_statement().
    ISC_STATUS(DC_FB_API* dsql_free_statement)(ISC_STATUS*, Handle*, unsigned short);
    /// Gives facts about a statement: isc_dsql_sql_info().
    ISC_STATUS(DC_FB_API* dsql_sql_info)(ISC_STATUS*, Handle*, short, const char*, short, char*);
    /// Makes a BLOB for writing: isc_create_blob2().
    ISC_STATUS(DC_FB_API* create_blob2)(ISC_STATUS*, Handle*, Handle*, Handle*, ISC_QUAD*, short, const char*);
    /// Opens a BLOB for reading: isc_open_blob2().
    ISC_STATUS(DC_FB_API* open_blob2)
    (ISC_STATUS*, Handle*, Handle*, Handle*, ISC_QUAD*, ISC_USHORT, const unsigned char*);
    /// Reads a part of a BLOB: isc_get_segment().
    ISC_STATUS(DC_FB_API* get_segment)(ISC_STATUS*, Handle*, unsigned short*, unsigned short, char*);
    /// Writes a part of a BLOB: isc_put_segment().
    ISC_STATUS(DC_FB_API* put_segment)(ISC_STATUS*, Handle*, unsigned short, const char*);
    /// Closes a BLOB: isc_close_blob().
    ISC_STATUS(DC_FB_API* close_blob)(ISC_STATUS*, Handle*);
    /// Gives the next message of a status vector: fb_interpret().
    ISC_LONG(DC_FB_API* interpret)(char*, unsigned int, const ISC_STATUS**);
    /// Gives the SQLSTATE code of a status vector: fb_sqlstate().
    void(DC_FB_API* sqlstate)(char*, const ISC_STATUS*);
    /// Reads a little-endian integer of an information buffer: isc_vax_integer().
    ISC_LONG(DC_FB_API* vax_integer)(const char*, short);
};

}  // namespace dc::db::detail::fb
