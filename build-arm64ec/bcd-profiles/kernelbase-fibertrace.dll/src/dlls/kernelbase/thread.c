/*
 * Win32 threads
 *
 * Copyright 1996, 2002, 2019 Alexandre Julliard
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <string.h>
#include <limits.h>

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "winternl.h"

#include "kernelbase.h"
#include "wine/exception.h"
#include "wine/asm.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(thread);


/***********************************************************************
 * Threads
 ***********************************************************************/


static DWORD rtlmode_to_win32mode( DWORD rtlmode )
{
    DWORD win32mode = 0;

    if (rtlmode & 0x10) win32mode |= SEM_FAILCRITICALERRORS;
    if (rtlmode & 0x20) win32mode |= SEM_NOGPFAULTERRORBOX;
    if (rtlmode & 0x40) win32mode |= SEM_NOOPENFILEERRORBOX;
    return win32mode;
}


/***************************************************************************
 *           CreateRemoteThread   (kernelbase.@)
 */
HANDLE WINAPI DECLSPEC_HOTPATCH CreateRemoteThread( HANDLE process, SECURITY_ATTRIBUTES *sa, SIZE_T stack,
                                                    LPTHREAD_START_ROUTINE start, LPVOID param,
                                                    DWORD flags, DWORD *id )
{
    return CreateRemoteThreadEx( process, sa, stack, start, param, flags, NULL, id );
}

struct proc_thread_attr
{
    DWORD_PTR attr;
    SIZE_T size;
    void *value;
};

struct _PROC_THREAD_ATTRIBUTE_LIST
{
    DWORD mask;  /* bitmask of items in list */
    DWORD size;  /* max number of items in list */
    DWORD count; /* number of items in list */
    DWORD pad;
    DWORD_PTR unk;
    struct proc_thread_attr attrs[];
};

/***************************************************************************
 *           CreateRemoteThreadEx   (kernelbase.@)
 */
HANDLE WINAPI DECLSPEC_HOTPATCH CreateRemoteThreadEx( HANDLE process, SECURITY_ATTRIBUTES *sa,
                                                      SIZE_T stack, LPTHREAD_START_ROUTINE start,
                                                      LPVOID param, DWORD flags,
                                                      LPPROC_THREAD_ATTRIBUTE_LIST attributes, DWORD *id )
{
    ULONG_PTR buffer[offsetof( PS_ATTRIBUTE_LIST, Attributes[3] ) / sizeof(ULONG_PTR)];
    PS_ATTRIBUTE_LIST *attr_list = (PS_ATTRIBUTE_LIST *)buffer;
    struct _ACTIVATION_CONTEXT *actctx;
    HANDLE handle;
    CLIENT_ID client_id;
    TEB *teb;
    ULONG count = 0, ret;
    OBJECT_ATTRIBUTES attr;
    SIZE_T stack_reserve = 0, stack_commit = 0;
    GROUP_AFFINITY *group_affinity = NULL;

    if (attributes)
    {
        DWORD i;
        for (i = 0; i < attributes->count; i++)
            switch (attributes->attrs[i].attr)
            {
            case PROC_THREAD_ATTRIBUTE_GROUP_AFFINITY:
                group_affinity = attributes->attrs[i].value;
                break;
            default:
                FIXME("thread attributes %Ix ignored\n", attributes->attrs[i].attr);
                break;
            }
    }

    if (flags & STACK_SIZE_PARAM_IS_A_RESERVATION) stack_reserve = stack;
    else stack_commit = stack;

    attr_list->Attributes[count].Attribute    = PS_ATTRIBUTE_CLIENT_ID;
    attr_list->Attributes[count].Size         = sizeof(client_id);
    attr_list->Attributes[count].ValuePtr     = &client_id;
    attr_list->Attributes[count].ReturnLength = NULL;
    count++;
    attr_list->Attributes[count].Attribute    = PS_ATTRIBUTE_TEB_ADDRESS;
    attr_list->Attributes[count].Size         = sizeof(teb);
    attr_list->Attributes[count].ValuePtr     = &teb;
    attr_list->Attributes[count].ReturnLength = NULL;
    count++;
    if (group_affinity)
    {
        attr_list->Attributes[count].Attribute    = PS_ATTRIBUTE_GROUP_AFFINITY;
        attr_list->Attributes[count].Size         = sizeof(*group_affinity);
        attr_list->Attributes[count].ValuePtr     = group_affinity;
        attr_list->Attributes[count].ReturnLength = NULL;
        count++;
    }
    attr_list->TotalLength = offsetof( PS_ATTRIBUTE_LIST, Attributes[count] );

    InitializeObjectAttributes( &attr, NULL, 0, NULL, sa ? sa->lpSecurityDescriptor : NULL );
    if (sa && sa->bInheritHandle) attr.Attributes |= OBJ_INHERIT;

    RtlGetActiveActivationContext( &actctx );

    if (!set_ntstatus( NtCreateThreadEx( &handle, THREAD_ALL_ACCESS, &attr, process,
                                         (PRTL_THREAD_START_ROUTINE)start, param,
                                         THREAD_CREATE_FLAGS_CREATE_SUSPENDED, 0,
                                         stack_commit, stack_reserve, attr_list )))
    {
        if (actctx) RtlReleaseActivationContext( actctx );
        return 0;
    }

    if (actctx)
    {
        ULONG_PTR cookie;
        RtlActivateActivationContextEx( 0, teb, actctx, &cookie );
        RtlReleaseActivationContext( actctx );
    }

    if (id) *id = HandleToULong( client_id.UniqueThread );
    if (!(flags & CREATE_SUSPENDED)) NtResumeThread( handle, &ret );
    return handle;
}


/***********************************************************************
 *           CreateThread   (kernelbase.@)
 */
HANDLE WINAPI DECLSPEC_HOTPATCH CreateThread( SECURITY_ATTRIBUTES *sa, SIZE_T stack,
                                              LPTHREAD_START_ROUTINE start, LPVOID param,
                                              DWORD flags, LPDWORD id )
{
     return CreateRemoteThread( GetCurrentProcess(), sa, stack, start, param, flags, id );
}


/***********************************************************************
 *           FreeLibraryAndExitThread   (kernelbase.@)
 */
void WINAPI DECLSPEC_HOTPATCH FreeLibraryAndExitThread( HINSTANCE module, DWORD exit_code )
{
    FreeLibrary( module );
    RtlExitUserThread( exit_code );
}


/***********************************************************************
 *	     GetCurrentThreadStackLimits   (kernelbase.@)
 */
void WINAPI DECLSPEC_HOTPATCH GetCurrentThreadStackLimits( ULONG_PTR *low, ULONG_PTR *high )
{
    *low = (ULONG_PTR)NtCurrentTeb()->DeallocationStack;
    *high = (ULONG_PTR)NtCurrentTeb()->Tib.StackBase;
}


/***********************************************************************
 *           GetCurrentThread   (kernelbase.@)
 */
HANDLE WINAPI kernelbase_GetCurrentThread(void)
{
    return (HANDLE)~(ULONG_PTR)1;
}


/***********************************************************************
 *           GetCurrentThreadId   (kernelbase.@)
 */
DWORD WINAPI kernelbase_GetCurrentThreadId(void)
{
    return HandleToULong( NtCurrentTeb()->ClientId.UniqueThread );
}


/**********************************************************************
 *           GetExitCodeThread   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH GetExitCodeThread( HANDLE thread, LPDWORD exit_code )
{
    THREAD_BASIC_INFORMATION info;
    NTSTATUS status = NtQueryInformationThread( thread, ThreadBasicInformation,
                                                &info, sizeof(info), NULL );
    if (!status && exit_code) *exit_code = info.ExitStatus;
    return set_ntstatus( status );
}


/**********************************************************************
 *           GetLastError   (kernelbase.@)
 */
DWORD WINAPI kernelbase_GetLastError(void)
{
    return NtCurrentTeb()->LastErrorValue;
}


/**********************************************************************
 *           GetProcessIdOfThread   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH GetProcessIdOfThread( HANDLE thread )
{
    THREAD_BASIC_INFORMATION tbi;

    if (!set_ntstatus( NtQueryInformationThread( thread, ThreadBasicInformation, &tbi, sizeof(tbi), NULL)))
        return 0;
    return HandleToULong( tbi.ClientId.UniqueProcess );
}


/***********************************************************************
 *           GetThreadContext   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH GetThreadContext( HANDLE thread, CONTEXT *context )
{
    return set_ntstatus( NtGetContextThread( thread, context ));
}


/***********************************************************************
 *           GetThreadErrorMode   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH GetThreadErrorMode(void)
{
    return rtlmode_to_win32mode( RtlGetThreadErrorMode() );
}


/***********************************************************************
 *           GetThreadGroupAffinity   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH GetThreadGroupAffinity( HANDLE thread, GROUP_AFFINITY *affinity )
{
    if (!affinity)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    return set_ntstatus( NtQueryInformationThread( thread, ThreadGroupInformation,
                                                   affinity, sizeof(*affinity), NULL ));
}


/***********************************************************************
 *	     GetThreadIOPendingFlag   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH GetThreadIOPendingFlag( HANDLE thread, PBOOL pending )
{
    return set_ntstatus( NtQueryInformationThread( thread, ThreadIsIoPending,
                                                   pending, sizeof(*pending), NULL ));
}


/**********************************************************************
 *           GetThreadId   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH GetThreadId( HANDLE thread )
{
    THREAD_BASIC_INFORMATION tbi;

    if (!set_ntstatus( NtQueryInformationThread( thread, ThreadBasicInformation, &tbi, sizeof(tbi), NULL)))
        return 0;
    return HandleToULong( tbi.ClientId.UniqueThread );
}


/***********************************************************************
 *           GetThreadIdealProcessorEx   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH GetThreadIdealProcessorEx( HANDLE thread, PROCESSOR_NUMBER *ideal )
{
    return set_ntstatus( NtQueryInformationThread( thread, ThreadIdealProcessorEx, ideal, sizeof(*ideal), NULL));
}


/***********************************************************************
 *	GetThreadLocale   (kernelbase.@)
 */
LCID WINAPI /* DECLSPEC_HOTPATCH */ GetThreadLocale(void)
{
    LCID ret = NtCurrentTeb()->CurrentLocale;
    if (!ret) NtCurrentTeb()->CurrentLocale = ret = GetUserDefaultLCID();
    return ret;
}


/**********************************************************************
 *           GetThreadPriority   (kernelbase.@)
 */
INT WINAPI DECLSPEC_HOTPATCH GetThreadPriority( HANDLE thread )
{
    THREAD_BASIC_INFORMATION info;

    if (!set_ntstatus( NtQueryInformationThread( thread, ThreadBasicInformation,
                                                 &info, sizeof(info), NULL )))
        return THREAD_PRIORITY_ERROR_RETURN;
    return info.BasePriority;
}


/**********************************************************************
 *           GetThreadPriorityBoost   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH GetThreadPriorityBoost( HANDLE thread, BOOL *state )
{
    return set_ntstatus( NtQueryInformationThread( thread, ThreadPriorityBoost, state, sizeof(*state), NULL ));
}


/**********************************************************************
 *           GetThreadTimes   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH GetThreadTimes( HANDLE thread, LPFILETIME creationtime, LPFILETIME exittime,
                                              LPFILETIME kerneltime, LPFILETIME usertime )
{
    KERNEL_USER_TIMES times;

    if (!set_ntstatus( NtQueryInformationThread( thread, ThreadTimes, &times, sizeof(times), NULL )))
        return FALSE;

    if (creationtime)
    {
        creationtime->dwLowDateTime = times.CreateTime.u.LowPart;
        creationtime->dwHighDateTime = times.CreateTime.u.HighPart;
    }
    if (exittime)
    {
        exittime->dwLowDateTime = times.ExitTime.u.LowPart;
        exittime->dwHighDateTime = times.ExitTime.u.HighPart;
    }
    if (kerneltime)
    {
        kerneltime->dwLowDateTime = times.KernelTime.u.LowPart;
        kerneltime->dwHighDateTime = times.KernelTime.u.HighPart;
    }
    if (usertime)
    {
        usertime->dwLowDateTime = times.UserTime.u.LowPart;
        usertime->dwHighDateTime = times.UserTime.u.HighPart;
    }
    return TRUE;
}


/***********************************************************************
 *	     OpenThread   (kernelbase.@)
 */
HANDLE WINAPI DECLSPEC_HOTPATCH OpenThread( DWORD access, BOOL inherit, DWORD id )
{
    HANDLE handle;
    OBJECT_ATTRIBUTES attr;
    CLIENT_ID cid;

    InitializeObjectAttributes( &attr, NULL, inherit ? OBJ_INHERIT : 0, 0, NULL );
    cid.UniqueProcess = 0;
    cid.UniqueThread = ULongToHandle( id );

    if (!set_ntstatus( NtOpenThread( &handle, access, &attr, &cid ))) handle = 0;
    return handle;
}


/* callback for QueueUserAPC */
static void CALLBACK call_user_apc( ULONG_PTR arg1, ULONG_PTR arg2, ULONG_PTR arg3 )
{
    PAPCFUNC func = (PAPCFUNC)arg1;
    func( arg2 );
}

/***********************************************************************
 *	     QueueUserAPC   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH QueueUserAPC( PAPCFUNC func, HANDLE thread, ULONG_PTR data )
{
    return set_ntstatus( NtQueueApcThread( thread, call_user_apc, (ULONG_PTR)func, data, 0 ));
}


/***********************************************************************
 *	     QueueUserAPC2   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH QueueUserAPC2( PAPCFUNC func, HANDLE thread, ULONG_PTR data, QUEUE_USER_APC_FLAGS flags )
{
    return set_ntstatus( NtQueueApcThreadEx2( thread, NULL, flags, call_user_apc, (ULONG_PTR)func, data, 0 ));
}


/***********************************************************************
 *           QueryThreadCycleTime   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH QueryThreadCycleTime( HANDLE thread, ULONG64 *cycle )
{
    static int once;
    if (!once++) FIXME( "(%p,%p): stub!\n", thread, cycle );
    SetLastError( ERROR_CALL_NOT_IMPLEMENTED );
    return FALSE;
}


/**********************************************************************
 *           ResumeThread   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH ResumeThread( HANDLE thread )
{
    DWORD ret;

    if (!set_ntstatus( NtResumeThread( thread, &ret ))) ret = ~0U;
    return ret;
}


/***********************************************************************
 *           SetThreadContext   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SetThreadContext( HANDLE thread, const CONTEXT *context )
{
    return set_ntstatus( NtSetContextThread( thread, context ));
}


/***********************************************************************
 *           SetThreadDescription   (kernelbase.@)
 */
HRESULT WINAPI DECLSPEC_HOTPATCH SetThreadDescription( HANDLE thread, PCWSTR description )
{
    THREAD_NAME_INFORMATION info;
    int length;

    TRACE( "(%p, %s)\n", thread, debugstr_w( description ));

    length = description ? lstrlenW( description ) * sizeof(WCHAR) : 0;

    if (length > USHRT_MAX)
        return HRESULT_FROM_NT(STATUS_INVALID_PARAMETER);

    info.ThreadName.Length = info.ThreadName.MaximumLength = length;
    info.ThreadName.Buffer = (WCHAR *)description;

    return HRESULT_FROM_NT(NtSetInformationThread( thread, ThreadNameInformation, &info, sizeof(info) ));
}

/***********************************************************************
 *           GetThreadDescription   (kernelbase.@)
 */
HRESULT WINAPI DECLSPEC_HOTPATCH GetThreadDescription( HANDLE thread, WCHAR **description )
{
    THREAD_NAME_INFORMATION *info;
    NTSTATUS status;
    ULONG length;

    TRACE( "(%p, %p)\n", thread, description );

    *description = NULL;

    length = 0;
    status = NtQueryInformationThread( thread, ThreadNameInformation, NULL, 0, &length );
    if (status != STATUS_BUFFER_TOO_SMALL)
        return HRESULT_FROM_NT(status);

    if (!(info = HeapAlloc( GetProcessHeap(), 0, length )))
        return HRESULT_FROM_NT(STATUS_NO_MEMORY);

    status = NtQueryInformationThread( thread, ThreadNameInformation, info, length, &length );
    if (!status)
    {
        if (!(*description = LocalAlloc( 0, info->ThreadName.Length + sizeof(WCHAR))))
            status = STATUS_NO_MEMORY;
        else
        {
            if (info->ThreadName.Length)
                memcpy(*description, info->ThreadName.Buffer, info->ThreadName.Length);
            (*description)[info->ThreadName.Length / sizeof(WCHAR)] = 0;
        }
    }

    HeapFree(GetProcessHeap(), 0, info);

    return HRESULT_FROM_NT(status);
}

/***********************************************************************
 *           SetThreadErrorMode   (kernelbase.@)
 */
BOOL WINAPI SetThreadErrorMode( DWORD mode, DWORD *old )
{
    NTSTATUS status;
    DWORD new = 0;

    if (mode & ~(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX))
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    if (mode & SEM_FAILCRITICALERRORS) new |= 0x10;
    if (mode & SEM_NOGPFAULTERRORBOX) new |= 0x20;
    if (mode & SEM_NOOPENFILEERRORBOX) new |= 0x40;

    status = RtlSetThreadErrorMode( new, old );
    if (!status && old) *old = rtlmode_to_win32mode( *old );
    return set_ntstatus( status );
}


/***********************************************************************
 *           SetThreadGroupAffinity   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SetThreadGroupAffinity( HANDLE thread, const GROUP_AFFINITY *new,
                                                      GROUP_AFFINITY *old )
{
    if (old && !GetThreadGroupAffinity( thread, old )) return FALSE;
    return set_ntstatus( NtSetInformationThread( thread, ThreadGroupInformation, new, sizeof(*new) ));
}


/**********************************************************************
 *           SetThreadIdealProcessor   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH SetThreadIdealProcessor( HANDLE thread, DWORD proc )
{
    NTSTATUS status;

    status = NtSetInformationThread( thread, ThreadIdealProcessor, &proc, sizeof(proc) );
    if (NT_SUCCESS(status)) return status;

    SetLastError( RtlNtStatusToDosError( status ));
    return ~0u;
}


/***********************************************************************
 *           SetThreadIdealProcessorEx   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SetThreadIdealProcessorEx( HANDLE thread, PROCESSOR_NUMBER *ideal,
                                                         PROCESSOR_NUMBER *previous )
{
    DWORD prev;

    TRACE( "(%p %p %p)\n", thread, ideal, previous );

    /* The ideal processor is a scheduling hint. Windows succeeds for any valid
     * processor; Intel Embree (Counter-Strike 2) treats a failure as fatal. */
    if (!ideal || ideal->Group || ideal->Number >= MAXIMUM_PROCESSORS)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    prev = SetThreadIdealProcessor( thread, ideal->Number );
    if (prev == ~0u) return FALSE;
    if (previous)
    {
        previous->Group = 0;
        previous->Number = prev;
        previous->Reserved = 0;
    }
    return TRUE;
}


/**********************************************************************
 *	SetThreadLocale   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SetThreadLocale( LCID lcid )
{
    lcid = ConvertDefaultLocale( lcid );
    if (lcid != GetThreadLocale())
    {
        if (!IsValidLocale( lcid, LCID_SUPPORTED ))
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        NtCurrentTeb()->CurrentLocale = lcid;
    }
    return TRUE;
}


/**********************************************************************
 *           SetThreadPriority   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SetThreadPriority( HANDLE thread, INT priority )
{
    DWORD prio = priority;
    return set_ntstatus( NtSetInformationThread( thread, ThreadBasePriority, &prio, sizeof(prio) ));
}


/**********************************************************************
 *           SetThreadPriorityBoost   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SetThreadPriorityBoost( HANDLE thread, BOOL disable )
{
    return set_ntstatus( NtSetInformationThread( thread, ThreadPriorityBoost, &disable, sizeof(disable) ));
}


/**********************************************************************
 *           SetThreadStackGuarantee   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SetThreadStackGuarantee( ULONG *size )
{
    ULONG prev_size = NtCurrentTeb()->GuaranteedStackBytes;
    ULONG new_size = (*size + 4095) & ~4095;

    /* at least 2 pages on 64-bit */
    if (sizeof(void *) > sizeof(int) && new_size) new_size = max( new_size, 8192 );

    *size = prev_size;
    if (new_size >= (char *)NtCurrentTeb()->Tib.StackBase - (char *)NtCurrentTeb()->DeallocationStack)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    if (new_size > prev_size) NtCurrentTeb()->GuaranteedStackBytes = (new_size + 4095) & ~4095;
    return TRUE;
}


/**********************************************************************
 *            SetThreadInformation   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SetThreadInformation( HANDLE thread, THREAD_INFORMATION_CLASS info_class,
        VOID *info, DWORD size )
{
    switch (info_class)
    {
        case ThreadMemoryPriority:
            return set_ntstatus( NtSetInformationThread( thread, ThreadPagePriority, info, size ));
        case ThreadPowerThrottling:
            return set_ntstatus( NtSetInformationThread( thread, ThreadPowerThrottlingState, info, size ));
        default:
            FIXME("Unsupported class %u.\n", info_class);
            return FALSE;
    }
}


/**********************************************************************
 *           SuspendThread   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH SuspendThread( HANDLE thread )
{
    DWORD ret;

    /* NT in Win9x mode returns 0 for current thread. */
    if ((GetVersion() & 0x80000000) && GetThreadId( thread ) == GetCurrentThreadId())
        return 0;

    if (!set_ntstatus( NtSuspendThread( thread, &ret ))) ret = ~0U;
    return ret;
}


/***********************************************************************
 *           SwitchToThread   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SwitchToThread(void)
{
    return (NtYieldExecution() != STATUS_NO_YIELD_PERFORMED);
}


/**********************************************************************
 *           TerminateThread   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH TerminateThread( HANDLE handle, DWORD exit_code )
{
    return set_ntstatus( NtTerminateThread( handle, exit_code ));
}


/**********************************************************************
 *           TlsAlloc   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH TlsAlloc(void)
{
    DWORD index;
    PEB * const peb = NtCurrentTeb()->Peb;

    RtlAcquirePebLock();
    index = RtlFindClearBitsAndSet( peb->TlsBitmap, 1, 1 );
    if (index != ~0U) NtCurrentTeb()->TlsSlots[index] = 0; /* clear the value */
    else
    {
        index = RtlFindClearBitsAndSet( peb->TlsExpansionBitmap, 1, 0 );
        if (index != ~0U)
        {
            if (!NtCurrentTeb()->TlsExpansionSlots &&
                !(NtCurrentTeb()->TlsExpansionSlots = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY,
                                         8 * sizeof(peb->TlsExpansionBitmapBits) * sizeof(void*) )))
            {
                RtlClearBits( peb->TlsExpansionBitmap, index, 1 );
                index = ~0U;
                SetLastError( ERROR_NOT_ENOUGH_MEMORY );
            }
            else
            {
                NtCurrentTeb()->TlsExpansionSlots[index] = 0; /* clear the value */
                index += TLS_MINIMUM_AVAILABLE;
            }
        }
        else SetLastError( ERROR_NO_MORE_ITEMS );
    }
    RtlReleasePebLock();
    return index;
}


/**********************************************************************
 *           TlsFree   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH TlsFree( DWORD index )
{
    BOOL ret;

    RtlAcquirePebLock();
    if (index >= TLS_MINIMUM_AVAILABLE)
    {
        ret = RtlAreBitsSet( NtCurrentTeb()->Peb->TlsExpansionBitmap, index - TLS_MINIMUM_AVAILABLE, 1 );
        if (ret) RtlClearBits( NtCurrentTeb()->Peb->TlsExpansionBitmap, index - TLS_MINIMUM_AVAILABLE, 1 );
    }
    else
    {
        ret = RtlAreBitsSet( NtCurrentTeb()->Peb->TlsBitmap, index, 1 );
        if (ret) RtlClearBits( NtCurrentTeb()->Peb->TlsBitmap, index, 1 );
    }
    if (ret) NtSetInformationThread( GetCurrentThread(), ThreadZeroTlsCell, &index, sizeof(index) );
    else SetLastError( ERROR_INVALID_PARAMETER );
    RtlReleasePebLock();
    return ret;
}


/**********************************************************************
 *           TlsGetValue   (kernelbase.@)
 */
LPVOID WINAPI DECLSPEC_HOTPATCH TlsGetValue( DWORD index )
{
    SetLastError( ERROR_SUCCESS );
    if (index < TLS_MINIMUM_AVAILABLE) return NtCurrentTeb()->TlsSlots[index];

    index -= TLS_MINIMUM_AVAILABLE;
    if (index >= 8 * sizeof(NtCurrentTeb()->Peb->TlsExpansionBitmapBits))
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return NULL;
    }
    if (!NtCurrentTeb()->TlsExpansionSlots) return NULL;
    return NtCurrentTeb()->TlsExpansionSlots[index];
}


/**********************************************************************
 *           TlsSetValue   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH TlsSetValue( DWORD index, LPVOID value )
{
    if (index < TLS_MINIMUM_AVAILABLE)
    {
        NtCurrentTeb()->TlsSlots[index] = value;
    }
    else
    {
        index -= TLS_MINIMUM_AVAILABLE;
        if (index >= 8 * sizeof(NtCurrentTeb()->Peb->TlsExpansionBitmapBits))
        {
            SetLastError( ERROR_INVALID_PARAMETER );
            return FALSE;
        }
        if (!NtCurrentTeb()->TlsExpansionSlots &&
            !(NtCurrentTeb()->TlsExpansionSlots = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY,
                         8 * sizeof(NtCurrentTeb()->Peb->TlsExpansionBitmapBits) * sizeof(void*) )))
        {
            SetLastError( ERROR_NOT_ENOUGH_MEMORY );
            return FALSE;
        }
        NtCurrentTeb()->TlsExpansionSlots[index] = value;
    }
    return TRUE;
}


/***********************************************************************
 *           Wow64GetThreadContext   (kernelbase.@)
 */
BOOL WINAPI Wow64GetThreadContext( HANDLE handle, WOW64_CONTEXT *context)
{
#ifdef __i386__
    return set_ntstatus( NtGetContextThread( handle, (CONTEXT *)context ));
#elif defined(__x86_64__)
    return set_ntstatus( RtlWow64GetThreadContext( handle, context ));
#else
    return set_ntstatus( STATUS_NOT_IMPLEMENTED );
#endif
}


/***********************************************************************
 *           Wow64SetThreadContext   (kernelbase.@)
 */
BOOL WINAPI Wow64SetThreadContext( HANDLE handle, const WOW64_CONTEXT *context)
{
#ifdef __i386__
    return set_ntstatus( NtSetContextThread( handle, (const CONTEXT *)context ));
#elif defined(__x86_64__)
    return set_ntstatus( RtlWow64SetThreadContext( handle, context ));
#else
    return set_ntstatus( STATUS_NOT_IMPLEMENTED );
#endif
}


/***********************************************************************
 * Fibers
 ***********************************************************************/


struct fiber_actctx
{
    ACTIVATION_CONTEXT_STACK stack_space;    /* activation context stack space */
    ACTIVATION_CONTEXT_STACK *stack_ptr;     /* last value of ActivationContextStackPointer */
};

struct fiber_data
{
    LPVOID                param;             /* 00/00 fiber param */
    void                 *except;            /* 04/08 saved exception handlers list */
    void                 *stack_base;        /* 08/10 top of fiber stack */
    void                 *stack_limit;       /* 0c/18 fiber stack low-water mark */
    void                 *stack_allocation;  /* 10/20 base of the fiber stack allocation */
    CONTEXT               context;           /* 14/30 fiber context */
    DWORD                 flags;             /*       fiber flags */
    LPFIBER_START_ROUTINE start;             /*       start routine */
    void                 *fls_slots;         /*       fiber storage slots */
    struct fiber_actctx   actctx;            /*       activation context state */
    LONG                  ft_index;          /*       madeira-bcd fiber trace: table index + 1 */
};

#ifdef __i386__
extern void WINAPI switch_fiber( CONTEXT *old, CONTEXT *new );
__ASM_STDCALL_FUNC( switch_fiber, 8,
                    "movl 4(%esp),%ecx\n\t"     /* old */
                    "movl %edi,0x9c(%ecx)\n\t"  /* old->Edi */
                    "movl %esi,0xa0(%ecx)\n\t"  /* old->Esi */
                    "movl %ebx,0xa4(%ecx)\n\t"  /* old->Ebx */
                    "movl %ebp,0xb4(%ecx)\n\t"  /* old->Ebp */
                    "movl 0(%esp),%eax\n\t"
                    "movl %eax,0xb8(%ecx)\n\t"  /* old->Eip */
                    "leal 12(%esp),%eax\n\t"
                    "movl %eax,0xc4(%ecx)\n\t"  /* old->Esp */
                    "movl 8(%esp),%ecx\n\t"     /* new */
                    "movl 0x9c(%ecx),%edi\n\t"  /* new->Edi */
                    "movl 0xa0(%ecx),%esi\n\t"  /* new->Esi */
                    "movl 0xa4(%ecx),%ebx\n\t"  /* new->Ebx */
                    "movl 0xb4(%ecx),%ebp\n\t"  /* new->Ebp */
                    "movl 0xc4(%ecx),%esp\n\t"  /* new->Esp */
                    "jmp *0xb8(%ecx)" )         /* new->Eip */
#elif defined(__arm64ec__)
static void __attribute__((naked)) WINAPI switch_fiber( CONTEXT *old, CONTEXT *new )
{
    asm( "mov x2, sp\n\t"
         "stp x27, x2,  [x0, #0x90]\n\t"  /* old->Rbx,Rsp */
         "str x29,      [x0, #0xa0]\n\t"  /* old->Rbp */
         "stp x25, x26, [x0, #0xa8]\n\t"  /* old->Rsi,Rdi */
         "stp x19, x20, [x0, #0xd8]\n\t"  /* old->R12,R13 */
         "stp x21, x22, [x0, #0xe8]\n\t"  /* old->R14,R15 */
         "str x30,      [x0, #0xf8]\n\t"  /* old->Rip */
         "stp q8,  q9,  [x0, #0x220]\n\t" /* old->Xmm8,Xmm9 */
         "stp q10, q11, [x0, #0x240]\n\t" /* old->Xmm10,Xmm11 */
         "stp q12, q13, [x0, #0x260]\n\t" /* old->Xmm12,Xmm13 */
         "stp q14, q15, [x0, #0x280]\n\t" /* old->Xmm14,Xmm15 */
         /* FIXME: MxCsr */
         "ldp x27, x2,  [x1, #0x90]\n\t"  /* old->Rbx,Rsp */
         "ldr x29,      [x1, #0xa0]\n\t"  /* old->Rbp */
         "ldp x25, x26, [x1, #0xa8]\n\t"  /* old->Rsi,Rdi */
         "ldp x19, x20, [x1, #0xd8]\n\t"  /* old->R12,R13 */
         "ldp x21, x22, [x1, #0xe8]\n\t"  /* old->R14,R15 */
         "ldr x30,      [x1, #0xf8]\n\t"  /* old->Rip */
         "ldp q8,  q9,  [x1, #0x220]\n\t" /* old->Xmm8,Xmm9 */
         "ldp q10, q11, [x1, #0x240]\n\t" /* old->Xmm10,Xmm11 */
         "ldp q12, q13, [x1, #0x260]\n\t" /* old->Xmm12,Xmm13 */
         "ldp q14, q15, [x1, #0x280]\n\t" /* old->Xmm14,Xmm15 */
         "mov sp, x2\n\t"
         "ret" );
}
#elif defined(__x86_64__)
extern void WINAPI switch_fiber( CONTEXT *old, CONTEXT *new );
__ASM_GLOBAL_FUNC( switch_fiber,
                    "movq %rbx,0x90(%rcx)\n\t"       /* old->Rbx */
                    "leaq 0x8(%rsp),%rax\n\t"
                    "movq %rax,0x98(%rcx)\n\t"       /* old->Rsp */
                    "movq %rbp,0xa0(%rcx)\n\t"       /* old->Rbp */
                    "movq %rsi,0xa8(%rcx)\n\t"       /* old->Rsi */
                    "movq %rdi,0xb0(%rcx)\n\t"       /* old->Rdi */
                    "movq %r12,0xd8(%rcx)\n\t"       /* old->R12 */
                    "movq %r13,0xe0(%rcx)\n\t"       /* old->R13 */
                    "movq %r14,0xe8(%rcx)\n\t"       /* old->R14 */
                    "movq %r15,0xf0(%rcx)\n\t"       /* old->R15 */
                    "movq (%rsp),%rax\n\t"
                    "movq %rax,0xf8(%rcx)\n\t"       /* old->Rip */
                    "movdqa %xmm6,0x200(%rcx)\n\t"   /* old->Xmm6 */
                    "movdqa %xmm7,0x210(%rcx)\n\t"   /* old->Xmm7 */
                    "movdqa %xmm8,0x220(%rcx)\n\t"   /* old->Xmm8 */
                    "movdqa %xmm9,0x230(%rcx)\n\t"   /* old->Xmm9 */
                    "movdqa %xmm10,0x240(%rcx)\n\t"  /* old->Xmm10 */
                    "movdqa %xmm11,0x250(%rcx)\n\t"  /* old->Xmm11 */
                    "movdqa %xmm12,0x260(%rcx)\n\t"  /* old->Xmm12 */
                    "movdqa %xmm13,0x270(%rcx)\n\t"  /* old->Xmm13 */
                    "movdqa %xmm14,0x280(%rcx)\n\t"  /* old->Xmm14 */
                    "movdqa %xmm15,0x290(%rcx)\n\t"  /* old->Xmm15 */
                    "movq 0x90(%rdx),%rbx\n\t"       /* new->Rbx */
                    "movq 0xa0(%rdx),%rbp\n\t"       /* new->Rbp */
                    "movq 0xa8(%rdx),%rsi\n\t"       /* new->Rsi */
                    "movq 0xb0(%rdx),%rdi\n\t"       /* new->Rdi */
                    "movq 0xd8(%rdx),%r12\n\t"       /* new->R12 */
                    "movq 0xe0(%rdx),%r13\n\t"       /* new->R13 */
                    "movq 0xe8(%rdx),%r14\n\t"       /* new->R14 */
                    "movq 0xf0(%rdx),%r15\n\t"       /* new->R15 */
                    "movdqa 0x200(%rdx),%xmm6\n\t"   /* new->Xmm6 */
                    "movdqa 0x210(%rdx),%xmm7\n\t"   /* new->Xmm7 */
                    "movdqa 0x220(%rdx),%xmm8\n\t"   /* new->Xmm8 */
                    "movdqa 0x230(%rdx),%xmm9\n\t"   /* new->Xmm9 */
                    "movdqa 0x240(%rdx),%xmm10\n\t"  /* new->Xmm10 */
                    "movdqa 0x250(%rdx),%xmm11\n\t"  /* new->Xmm11 */
                    "movdqa 0x260(%rdx),%xmm12\n\t"  /* new->Xmm12 */
                    "movdqa 0x270(%rdx),%xmm13\n\t"  /* new->Xmm13 */
                    "movdqa 0x280(%rdx),%xmm14\n\t"  /* new->Xmm14 */
                    "movdqa 0x290(%rdx),%xmm15\n\t"  /* new->Xmm15 */
                    "movq 0x98(%rdx),%rsp\n\t"       /* new->Rsp */
                    "jmp *0xf8(%rdx)" )              /* new->Rip */
#elif defined(__arm__)
extern void WINAPI switch_fiber( CONTEXT *old, CONTEXT *new );
__ASM_GLOBAL_FUNC( switch_fiber,
                   "str r4, [r0, #0x14]\n\t"   /* old->R4 */
                   "str r5, [r0, #0x18]\n\t"   /* old->R5 */
                   "str r6, [r0, #0x1c]\n\t"   /* old->R6 */
                   "str r7, [r0, #0x20]\n\t"   /* old->R7 */
                   "str r8, [r0, #0x24]\n\t"   /* old->R8 */
                   "str r9, [r0, #0x28]\n\t"   /* old->R9 */
                   "str r10, [r0, #0x2c]\n\t"  /* old->R10 */
                   "str r11, [r0, #0x30]\n\t"  /* old->R11 */
                   "str sp, [r0, #0x38]\n\t"   /* old->Sp */
                   "str lr, [r0, #0x40]\n\t"   /* old->Pc */
                   "ldr r4, [r1, #0x14]\n\t"   /* new->R4 */
                   "ldr r5, [r1, #0x18]\n\t"   /* new->R5 */
                   "ldr r6, [r1, #0x1c]\n\t"   /* new->R6 */
                   "ldr r7, [r1, #0x20]\n\t"   /* new->R7 */
                   "ldr r8, [r1, #0x24]\n\t"   /* new->R8 */
                   "ldr r9, [r1, #0x28]\n\t"   /* new->R9 */
                   "ldr r10, [r1, #0x2c]\n\t"  /* new->R10 */
                   "ldr r11, [r1, #0x30]\n\t"  /* new->R11 */
                   "ldr sp, [r1, #0x38]\n\t"   /* new->Sp */
                   "ldr r2, [r1, #0x40]\n\t"   /* new->Pc */
                   "bx r2" )
#elif defined(__aarch64__)
extern void WINAPI switch_fiber( CONTEXT *old, CONTEXT *new );
__ASM_GLOBAL_FUNC( switch_fiber,
                   "stp x19, x20, [x0, #0xa0]\n\t"  /* old->X19,X20 */
                   "stp x21, x22, [x0, #0xb0]\n\t"  /* old->X21,X22 */
                   "stp x23, x24, [x0, #0xc0]\n\t"  /* old->X23,X24 */
                   "stp x25, x26, [x0, #0xd0]\n\t"  /* old->X25,X26 */
                   "stp x27, x28, [x0, #0xe0]\n\t"  /* old->X27,X28 */
                   "str x29, [x0, #0xf0]\n\t"       /* old->Fp */
                   "mov x2, sp\n\t"
                   "str x2, [x0, #0x100]\n\t"       /* old->Sp */
                   "str x30, [x0, #0x108]\n\t"      /* old->Pc */
                   "ldp x19, x20, [x1, #0xa0]\n\t"  /* new->X19,X20 */
                   "ldp x21, x22, [x1, #0xb0]\n\t"  /* new->X21,X22 */
                   "ldp x23, x24, [x1, #0xc0]\n\t"  /* new->X23,X24 */
                   "ldp x25, x26, [x1, #0xd0]\n\t"  /* new->X25,X26 */
                   "ldp x27, x28, [x1, #0xe0]\n\t"  /* new->X27,X28 */
                   "ldr x29, [x1, #0xf0]\n\t"       /* new->Fp */
                   "ldr x2, [x1, #0x100]\n\t"       /* new->Sp */
                   "ldr x30, [x1, #0x108]\n\t"      /* new->Pc */
                   "mov sp, x2\n\t"
                   "ret" )
#else
static void WINAPI switch_fiber( CONTEXT *old, CONTEXT *new )
{
    FIXME( "not implemented\n" );
    DbgBreakPoint();
}
#endif

/* madeira-bcd fiber trace begin (tools/patch-wine-kernelbase-fibertrace.py) */
/* Only in kernelbase-fibertrace.dll, which app/Madeira/WineProcessBridge.m links
 * as kernelbase.dll for a game with env.MADEIRA_FIBER_TRACE = 1. Wine's fiber
 * functions log nothing; Microsoft Flight Simulator 2024 stops with "FiberError"
 * once its job system has run out of free fibers (build 540). The table holds
 * one entry per fiber, found through fiber_data's ft_index; a switch costs two
 * interlocked operations and a tick read. Reports run on the switching thread,
 * at most every FT_REPORT_MS, and read other fibers' stacks under a page-fault
 * guard. Addresses inside the game's exe print as exe+offset. */
#define FT_MAX        1024
#define FT_SWITCHING  0x40000000   /* state: thread id | this while its thread leaves it */
#define FT_DEAD       0x7fffffff   /* state: deleted or converted back */
#define FT_STUCK_MS   3000
#define FT_REPORT_MS  2000
#define FT_LINES      256
#define FT_SCAN_BYTES 0x8000
#define FT_CALLS      8
#define FT_IO         6

struct ft_entry
{
    struct fiber_data *fiber;      /* set last: the entry is complete */
    void              *start;
    void              *param;
    void              *stack_base;
    void              *stack_alloc;
    SIZE_T             commit;
    SIZE_T             reserve;
    DWORD              flags;
    LONG               creator;    /* thread that created or converted it */
    LONG               converted;  /* a thread turned into a fiber */
    LONG volatile      state;      /* 0 parked, thread id running, | FT_SWITCHING being left, FT_DEAD */
    LONG               came_from;  /* index + 1 of the fiber its thread left to enter it */
    LONG               last_tid;
    LONG               stuck;      /* reported parked for FT_STUCK_MS, not run since */
    LONG               in;         /* switches into it */
    ULONGLONG          parked_at;  /* GetTickCount64() when it was last left */
};

static struct ft_entry ft_table[FT_MAX];
static LONG ft_used, ft_banner, ft_dumped, ft_full;
static LONG ft_lines_made, ft_lines_gone, ft_lines_wrong, ft_lines_back;
static LONGLONG ft_next_report;
static LONG ft_in_last;
static ULONGLONG ft_report_last;
static ULONG_PTR ft_exe_base, ft_exe_end;
/* overlapped reads done at once, pending, failed; ReadFileEx; completion-port
 * entries dequeued; GetOverlappedResult(Ex) results */
static LONG ft_io[FT_IO], ft_io_last[FT_IO];

void madeira_fibertrace_dump( const EXCEPTION_RECORD *rec, const CONTEXT *ctx );
void madeira_fibertrace_io( int what, LONG count );

static LONG ft_tid(void)
{
    return HandleToLong( NtCurrentTeb()->ClientId.UniqueThread );
}

static LONG ft_count(void)
{
    LONG n = ft_used;
    return n > FT_MAX ? FT_MAX : n;
}

/* append text, always terminated, never past size */
static void ft_cat( char *buf, size_t size, size_t *pos, const char *text )
{
    while (*text && *pos + 1 < size) buf[(*pos)++] = *text++;
    buf[*pos] = 0;
}

static void ft_out( const char *text )
{
    char line[720], head[40];
    size_t pos = 0;

    snprintf( head, sizeof(head), "[fiber-trace] %04x:%04x ",
              (unsigned int)HandleToULong( NtCurrentTeb()->ClientId.UniqueProcess ), (unsigned int)ft_tid() );
    head[sizeof(head) - 1] = 0;
    ft_cat( line, sizeof(line) - 1, &pos, head );
    ft_cat( line, sizeof(line) - 1, &pos, text );
    line[pos++] = '\n';
    line[pos] = 0;
    MESSAGE( "%s", line );
}

static void ft_narrow( char *out, size_t size, const WCHAR *str, size_t len, BOOL base_only )
{
    size_t i, start = 0, n = 0;

    if (!str) len = 0;
    if (base_only) for (i = 0; i < len; i++) if (str[i] == '\\' || str[i] == '/') start = i + 1;
    for (i = start; i < len && n + 1 < size; i++) out[n++] = (str[i] >= 0x20 && str[i] < 0x7f) ? (char)str[i] : '?';
    out[n] = 0;
}

/* exe+0x... inside the game's image, module+0x... inside another loaded one,
 * the address otherwise. The loader's list is walked without the loader lock
 * (a report must not wait for it), so callers hold a page-fault guard. */
static void ft_where( char *out, size_t size, ULONG_PTR addr )
{
    const LIST_ENTRY *head, *e;
    int n = 0;

    if (addr >= ft_exe_base && addr < ft_exe_end)
    {
        snprintf( out, size, "exe+0x%x", (unsigned int)(addr - ft_exe_base) );
        out[size - 1] = 0;
        return;
    }
    head = &NtCurrentTeb()->Peb->LdrData->InMemoryOrderModuleList;
    for (e = head->Flink; e && e != head && n < 4096; e = e->Flink, n++)
    {
        const LDR_DATA_TABLE_ENTRY *mod = CONTAINING_RECORD( e, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks );
        ULONG_PTR base = (ULONG_PTR)mod->DllBase;
        char name[40];

        if (addr < base || addr >= base + mod->SizeOfImage) continue;
        ft_narrow( name, sizeof(name), mod->BaseDllName.Buffer, mod->BaseDllName.Length / sizeof(WCHAR), FALSE );
        snprintf( out, size, "%s+0x%x", name, (unsigned int)(addr - base) );
        out[size - 1] = 0;
        return;
    }
    snprintf( out, size, "%p", (void *)addr );
    out[size - 1] = 0;
}

/* when an x64 call instruction ends at ret (a return address into the exe),
 * what it calls */
static BOOL ft_call( char *out, size_t size, ULONG_PTR ret )
{
    const BYTE *p = (const BYTE *)ret;
    char where[64];

    if (ret < ft_exe_base + 0x1000 || ret >= ft_exe_end) return FALSE;
    out[0] = 0;
    if (p[-6] == 0xff && p[-5] == 0x15)   /* call [rip+disp32]: an import or a pointer */
    {
        ULONG_PTR slot = ret + *(const INT *)(p - 4);

        if (slot >= ft_exe_base && slot + sizeof(ULONG_PTR) <= ft_exe_end)
            ft_where( where, sizeof(where), *(const ULONG_PTR *)slot );
        else
            snprintf( where, sizeof(where), "?" );
        where[sizeof(where) - 1] = 0;
        snprintf( out, size, "[exe+0x%x]=%s", (unsigned int)(slot - ft_exe_base), where );
    }
    else if (p[-5] == 0xe8)   /* call rel32 */
        ft_where( out, size, ret + *(const INT *)(p - 4) );
    else if (p[-6] == 0xff && (p[-5] & 0xf8) == 0x90 && (p[-5] & 7) != 4)   /* call [reg+disp32] */
        snprintf( out, size, "[r+0x%x]", (unsigned int)*(const INT *)(p - 4) );
    else if (p[-7] == 0xff && p[-6] == 0x94)   /* call [base+index*scale+disp32] */
        snprintf( out, size, "[r+r*s+0x%x]", (unsigned int)*(const INT *)(p - 4) );
    else if (p[-3] == 0xff && (p[-2] & 0xf8) == 0x50 && (p[-2] & 7) != 4)   /* call [reg+disp8] */
        snprintf( out, size, "[r+0x%x]", p[-1] );
    else if (p[-4] == 0xff && p[-3] == 0x54)   /* call [base+index*scale+disp8] */
        snprintf( out, size, "[r+r*s+0x%x]", p[-1] );
    else if (p[-2] == 0xff && (p[-1] & 0xf8) == 0xd0)   /* call reg */
        snprintf( out, size, "%s", "reg" );
    else if (p[-2] == 0xff && (p[-1] & 0xf8) == 0x10 && (p[-1] & 7) != 4 && (p[-1] & 7) != 5)   /* call [reg] */
        snprintf( out, size, "%s", "[reg]" );
    else
        return FALSE;
    out[size - 1] = 0;
    return TRUE;
}

/* up to max return addresses into the exe between sp and top that follow an x64
 * call, nearest first: " exe+0x...>callee" each */
static void ft_scan( char *out, size_t size, ULONG_PTR sp, ULONG_PTR top, int max )
{
    const ULONG_PTR *p;
    size_t pos = 0;
    int n = 0;

    out[0] = 0;
    if (!sp || top <= sp) return;
    if (top - sp > FT_SCAN_BYTES) top = sp + FT_SCAN_BYTES;
    for (p = (const ULONG_PTR *)((sp + 7) & ~(ULONG_PTR)7); (ULONG_PTR)(p + 1) <= top && n < max; p++)
    {
        char call[96], item[128];

        if (!ft_call( call, sizeof(call), *p )) continue;
        snprintf( item, sizeof(item), " exe+0x%x>%s", (unsigned int)(*p - ft_exe_base), call );
        item[sizeof(item) - 1] = 0;
        ft_cat( out, size, &pos, item );
        n++;
    }
}

static void ft_init(void)
{
    char name[64], line[240];

    if (!ft_exe_base || !ft_exe_end)
    {
        const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)NtCurrentTeb()->Peb->ImageBaseAddress;
        const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)((const char *)dos + dos->e_lfanew);

        ft_exe_base = (ULONG_PTR)dos;
        ft_exe_end = (ULONG_PTR)dos + nt->OptionalHeader.SizeOfImage;
    }
    if (InterlockedCompareExchange( &ft_banner, 1, 0 )) return;
    ft_narrow( name, sizeof(name), NtCurrentTeb()->Peb->ProcessParameters->ImagePathName.Buffer,
               NtCurrentTeb()->Peb->ProcessParameters->ImagePathName.Length / sizeof(WCHAR), TRUE );
    snprintf( line, sizeof(line), "%s on in %s: exe %p-%p; fibers parked %u ms or more are listed, a summary every %u ms",
              "fiber-trace-v1 madeira-bcd", name, (void *)ft_exe_base, (void *)ft_exe_end, FT_STUCK_MS, FT_REPORT_MS );
    line[sizeof(line) - 1] = 0;
    ft_out( line );
}

static struct ft_entry *ft_entry_of( const struct fiber_data *fiber )
{
    LONG i = fiber ? fiber->ft_index : 0;

    if (i < 1 || i > ft_count() || ft_table[i - 1].fiber != fiber) return NULL;
    return &ft_table[i - 1];
}

/* a new entry, NULL when the table is full; its fiber is set by the caller, last */
static struct ft_entry *ft_new( struct fiber_data *fiber )
{
    LONG i = InterlockedIncrement( &ft_used );

    if (i > FT_MAX)
    {
        fiber->ft_index = 0;
        if (!InterlockedExchange( &ft_full, 1 )) ft_out( "the table is full: later fibers are not traced" );
        return NULL;
    }
    fiber->ft_index = i;
    return &ft_table[i - 1];
}

/* the x64 call site of the fiber API called, from the current stack */
static void ft_caller( char *out, size_t size, const void *frame )
{
    __TRY
    {
        ft_scan( out, size, (ULONG_PTR)frame, (ULONG_PTR)NtCurrentTeb()->Tib.StackBase, 2 );
    }
    __EXCEPT_PAGE_FAULT
    {
        out[0] = 0;
    }
    __ENDTRY
}

static void ft_created( struct fiber_data *fiber, SIZE_T commit, SIZE_T reserve )
{
    struct ft_entry *e;
    char line[600], start[64], from[300];

    ft_init();
    if (!(e = ft_new( fiber ))) return;
    e->start = fiber->start;
    e->param = fiber->param;
    e->stack_base = fiber->stack_base;
    e->stack_alloc = fiber->stack_allocation;
    e->commit = commit;
    e->reserve = reserve;
    e->flags = fiber->flags;
    e->creator = ft_tid();
    InterlockedExchangePointer( (void **)&e->fiber, fiber );
    if (InterlockedIncrement( &ft_lines_made ) > FT_LINES) return;
    __TRY
    {
        ft_where( start, sizeof(start), (ULONG_PTR)fiber->start );
    }
    __EXCEPT_PAGE_FAULT
    {
        snprintf( start, sizeof(start), "?" );
    }
    __ENDTRY
    ft_caller( from, sizeof(from), __builtin_frame_address(0) );
    snprintf( line, sizeof(line), "#%d CreateFiberEx(commit 0x%x, reserve 0x%x, flags %#x, start %s, param %p) = %p, stack %p-%p; from%s",
              (int)fiber->ft_index, (unsigned int)commit, (unsigned int)reserve, (unsigned int)fiber->flags, start,
              fiber->param, fiber, fiber->stack_allocation, fiber->stack_base, from[0] ? from : " ?" );
    line[sizeof(line) - 1] = 0;
    ft_out( line );
}

static void ft_converted( struct fiber_data *fiber )
{
    struct ft_entry *e;
    char line[600], from[300];

    ft_init();
    if (!(e = ft_new( fiber ))) return;
    e->param = fiber->param;
    e->stack_base = fiber->stack_base;
    e->stack_alloc = fiber->stack_allocation;
    e->flags = fiber->flags;
    e->creator = e->last_tid = e->state = ft_tid();
    e->converted = 1;
    e->in = 1;
    InterlockedExchangePointer( (void **)&e->fiber, fiber );
    if (InterlockedIncrement( &ft_lines_made ) > FT_LINES) return;
    ft_caller( from, sizeof(from), __builtin_frame_address(0) );
    snprintf( line, sizeof(line), "#%d ConvertThreadToFiberEx(param %p, flags %#x) = %p, this thread, stack %p-%p; from%s",
              (int)fiber->ft_index, fiber->param, (unsigned int)fiber->flags, fiber, fiber->stack_allocation,
              fiber->stack_base, from[0] ? from : " ?" );
    line[sizeof(line) - 1] = 0;
    ft_out( line );
}

static void ft_wrong( const char *text )
{
    if (InterlockedIncrement( &ft_lines_wrong ) <= FT_LINES) ft_out( text );
}

/* DeleteFiber (deleted) or ConvertFiberToThread */
static void ft_gone( struct fiber_data *fiber, BOOL deleted )
{
    struct ft_entry *e = ft_entry_of( fiber );
    LONG prev, tid = ft_tid();
    BOOL self = fiber == NtCurrentTeb()->Tib.FiberData;
    char line[200];

    if (!e) return;
    prev = InterlockedExchange( &e->state, FT_DEAD );
    if (prev == FT_DEAD)
        snprintf( line, sizeof(line), "WRONG: %s of #%d, which is already gone", deleted ? "DeleteFiber" : "ConvertFiberToThread",
                  (int)fiber->ft_index );
    else if (!self && prev)
        snprintf( line, sizeof(line), "WRONG: DeleteFiber of #%d while thread %04x %s it", (int)fiber->ft_index,
                  (unsigned int)(prev & ~FT_SWITCHING), (prev & FT_SWITCHING) ? "is still leaving" : "runs" );
    else
        line[0] = 0;
    if (line[0])
    {
        line[sizeof(line) - 1] = 0;
        ft_wrong( line );
    }
    if (InterlockedIncrement( &ft_lines_gone ) > FT_LINES) return;
    snprintf( line, sizeof(line), "#%d %s, run %d times, last on %04x", (int)fiber->ft_index,
              !deleted ? "ConvertFiberToThread" : self ? "DeleteFiber of the running fiber: the thread exits" : "DeleteFiber",
              (int)e->in, (unsigned int)(self ? tid : e->last_tid) );
    line[sizeof(line) - 1] = 0;
    ft_out( line );
}

/* one fiber's line: state, start, how deep its stack is, and for a parked fiber
 * the x64 calls on its saved stack */
static void ft_entry_line( struct ft_entry *e, LONG index, ULONGLONG now, BOOL scan )
{
    char line[720], state[48], start[64], stack[600];
    LONG s = e->state;
    BOOL parked = !s && (e->in || e->converted);

    if (s == FT_DEAD) snprintf( state, sizeof(state), "gone" );
    else if (s & FT_SWITCHING) snprintf( state, sizeof(state), "being left by %04x", (unsigned int)(s & ~FT_SWITCHING) );
    else if (s) snprintf( state, sizeof(state), "running on %04x", (unsigned int)s );
    else if (!parked) snprintf( state, sizeof(state), "never run" );
    else snprintf( state, sizeof(state), "parked %u ms, last on %04x", (unsigned int)(now - e->parked_at),
                   (unsigned int)e->last_tid );
    state[sizeof(state) - 1] = 0;
    start[0] = stack[0] = 0;
    __TRY
    {
        if (e->converted) snprintf( start, sizeof(start), "a converted thread" );
        else
        {
            char where[64];
            ft_where( where, sizeof(where), (ULONG_PTR)e->start );
            snprintf( start, sizeof(start), "start %s", where );
        }
        start[sizeof(start) - 1] = 0;
#if defined(__x86_64__) || defined(__arm64ec__)
        if (scan && parked)
        {
            ULONG_PTR sp = e->fiber->context.Rsp, base = (ULONG_PTR)e->stack_base;
            char calls[520];

            ft_scan( calls, sizeof(calls), sp, base, FT_CALLS );
            snprintf( stack, sizeof(stack), "; stack used 0x%x of 0x%x; calls%s", (unsigned int)(base - sp),
                      (unsigned int)(base - (ULONG_PTR)e->stack_alloc), calls[0] ? calls : " none found" );
            stack[sizeof(stack) - 1] = 0;
        }
#endif
    }
    __EXCEPT_PAGE_FAULT
    {
        snprintf( stack, sizeof(stack), "; stack not readable" );
    }
    __ENDTRY
    snprintf( line, sizeof(line), "#%d %p %s, run %d times, %s%s", (int)(index + 1), e->fiber, state, (int)e->in, start, stack );
    line[sizeof(line) - 1] = 0;
    ft_out( line );
}

/* the summary, then the fibers newly parked for FT_STUCK_MS (all: every fiber) */
static void ft_report( ULONGLONG now, BOOL all )
{
    LONG i, n = ft_count(), running = 0, parked = 0, stuck = 0, idle = 0, leaving = 0, gone = 0, in = 0;
    LONG io[FT_IO];
    char line[600];

    for (i = 0; i < n; i++)
    {
        struct ft_entry *e = &ft_table[i];
        LONG s = e->state;

        if (!e->fiber) continue;
        in += e->in;
        if (s == FT_DEAD) gone++;
        else if (s & FT_SWITCHING) leaving++;
        else if (s) running++;
        else if (!e->in && !e->converted) idle++;
        else
        {
            parked++;
            if (now - e->parked_at >= FT_STUCK_MS) stuck++;
        }
    }
    for (i = 0; i < FT_IO; i++)
    {
        LONG v = ft_io[i];
        io[i] = v - ft_io_last[i];
        ft_io_last[i] = v;
    }
    snprintf( line, sizeof(line), "%s%d fibers: %d running, %d parked (%d for %u ms or more), %d never run, %d being left, %d gone;"
              " %d switches in %u ms; overlapped ReadFile %d done at once, %d pending, %d failed; ReadFileEx %d;"
              " completion-port entries %d; GetOverlappedResult %d",
              all ? "at the exception: " : "", (int)n, (int)running, (int)parked, (int)stuck, FT_STUCK_MS, (int)idle,
              (int)leaving, (int)gone, (int)(in - ft_in_last), (unsigned int)(now - ft_report_last), (int)io[0], (int)io[1],
              (int)io[2], (int)io[3], (int)io[4], (int)io[5] );
    line[sizeof(line) - 1] = 0;
    ft_out( line );
    ft_in_last = in;
    ft_report_last = now;
    for (i = 0; i < n; i++)
    {
        struct ft_entry *e = &ft_table[i];

        if (!e->fiber) continue;
        if (all)
        {
            if (e->state != FT_DEAD) ft_entry_line( e, i, now, TRUE );
        }
        else if (!e->state && !e->stuck && (e->in || e->converted) && now - e->parked_at >= FT_STUCK_MS)
        {
            e->stuck = 1;
            ft_entry_line( e, i, now, TRUE );
        }
    }
}

static void ft_switch( struct fiber_data *cur, struct fiber_data *new )
{
    struct ft_entry *c = ft_entry_of( cur ), *n = ft_entry_of( new );
    LONG tid = ft_tid(), prev;
    ULONGLONG now = GetTickCount64();
    LONGLONG next = ft_next_report;
    char line[200];

    if (!ft_banner) ft_init();
    if ((ULONGLONG)next <= now && InterlockedCompareExchange64( &ft_next_report, now + FT_REPORT_MS, next ) == next)
    {
        if (!next) ft_report_last = now;
        else ft_report( now, FALSE );
    }
    if (!cur)
    {
        snprintf( line, sizeof(line), "WRONG: SwitchToFiber(%p) on a thread that is not a fiber", new );
        ft_wrong( line );
        return;
    }
    if (cur == new)
    {
        if (n) n->in++;
        return;
    }
    if (!n)
    {
        snprintf( line, sizeof(line), "WRONG: SwitchToFiber(%p): not a fiber this process has (deleted, or never created)", new );
        ft_wrong( line );
    }
    else if ((prev = InterlockedCompareExchange( &n->state, tid, 0 )) == FT_DEAD)
    {
        snprintf( line, sizeof(line), "WRONG: SwitchToFiber(#%d), a deleted fiber", (int)new->ft_index );
        ft_wrong( line );
    }
    else
    {
        if (prev)
        {
            if (prev & FT_SWITCHING)
                snprintf( line, sizeof(line), "WRONG: SwitchToFiber(#%d) while thread %04x is still leaving it (its registers are not saved yet)",
                          (int)new->ft_index, (unsigned int)(prev & ~FT_SWITCHING) );
            else
                snprintf( line, sizeof(line), "WRONG: SwitchToFiber(#%d), which runs on thread %04x", (int)new->ft_index,
                          (unsigned int)prev );
            line[sizeof(line) - 1] = 0;
            ft_wrong( line );
            InterlockedExchange( &n->state, tid );
        }
        n->came_from = c ? (LONG)(c - ft_table) + 1 : 0;
        n->in++;
        n->last_tid = tid;
        if (n->stuck)
        {
            n->stuck = 0;
            if (InterlockedIncrement( &ft_lines_back ) <= FT_LINES)
            {
                snprintf( line, sizeof(line), "#%d runs again after %u ms parked", (int)new->ft_index,
                          (unsigned int)(now - n->parked_at) );
                ft_out( line );
            }
        }
    }
    if (c)
    {
        c->parked_at = now;
        InterlockedExchange( &c->state, tid | FT_SWITCHING );
    }
}

/* in the fiber just entered: the fiber its thread left is parked now */
static void ft_after_switch( struct fiber_data *me )
{
    struct ft_entry *e = ft_entry_of( me );
    LONG i;

    if (!e || !(i = e->came_from)) return;
    e->came_from = 0;
    if (i < 1 || i > ft_count()) return;
    InterlockedCompareExchange( &ft_table[i - 1].state, 0, ft_tid() | FT_SWITCHING );
}

static void ft_start_end( struct fiber_data *fiber, DWORD code, BOOL exception )
{
    char line[160];

    if (exception)
        snprintf( line, sizeof(line), "#%d raised %08x and nothing handled it: the thread is terminated", (int)fiber->ft_index,
                  (unsigned int)code );
    else
        snprintf( line, sizeof(line), "#%d start routine returned: the thread exits", (int)fiber->ft_index );
    ft_wrong( line );
}

/* An MSVC C++ exception (0xe06d7363) that reached UnhandledExceptionFilter,
 * fibers or not. Its parameters are { magic, object, ThrowInfo, image base };
 * ThrowInfo, its catchable type array, each catchable type and each type
 * descriptor are found through RVAs from that image. Logged: the thrown types
 * (decorated names, most derived first), what() when one of them is
 * std::exception (vftable, then __std_exception_data's text pointer, at that
 * type's this-displacement), the object's vftable and first words, and the x64
 * calls on the throwing stack. Ratchet & Clank: Rift Apart (build 550) died of
 * one its own crash handler reports as "Unknown exception". Every read is
 * under a page-fault guard; at most four exceptions are described. */
static void ft_cxx( const EXCEPTION_RECORD *rec, const CONTEXT *ctx )
{
    static LONG cxx_seen;
    char line[700], name[100], text[200], where[64], calls[600];
    size_t pos = 0;
    ULONG_PTR obj, base, info;
    volatile INT what_disp = -1;

    if (rec->ExceptionCode != 0xe06d7363 || rec->NumberParameters < 4) return;
    if (InterlockedIncrement( &cxx_seen ) > 4) return;
    ft_init();
    obj = rec->ExceptionInformation[1];
    info = rec->ExceptionInformation[2];
    base = rec->ExceptionInformation[3];
    snprintf( line, sizeof(line), "unhandled C++ exception: object %p, ThrowInfo %p, image %p, types:",
              (void *)obj, (void *)info, (void *)base );
    line[sizeof(line) - 1] = 0;
    pos = strlen( line );
    __TRY
    {
        /* ThrowInfo: attributes, unwind, forward compat, catchable type array */
        const INT *types = (const INT *)(base + ((const INT *)info)[3]);
        INT i, n = types[0];

        for (i = 0; i < n && i < 8; i++)
        {
            /* CatchableType: properties, type descriptor, mdisp, pdisp, vdisp, size, copy;
             * TypeDescriptor: vftable, spare, then the decorated name */
            const INT *ct = (const INT *)(base + types[1 + i]);
            const char *tn = (const char *)(base + ct[1] + 2 * sizeof(void *));
            size_t k;

            for (k = 0; k + 1 < sizeof(name) && tn[k]; k++) name[k] = (tn[k] >= 0x20 && tn[k] < 0x7f) ? tn[k] : '?';
            name[k] = 0;
            ft_cat( line, sizeof(line), &pos, " " );
            ft_cat( line, sizeof(line), &pos, name );
            if (!strcmp( name, ".?AVexception@std@@" )) what_disp = ct[2];
        }
    }
    __EXCEPT_PAGE_FAULT
    {
        ft_cat( line, sizeof(line), &pos, " (unreadable)" );
    }
    __ENDTRY
    ft_out( line );

    if (what_disp >= 0)
    {
        text[0] = 0;
        __TRY
        {
            const char *w = *(const char *const *)(obj + what_disp + sizeof(void *));
            size_t k;

            for (k = 0; w && k + 1 < sizeof(text) && w[k]; k++) text[k] = (w[k] >= 0x20 && w[k] < 0x7f) ? w[k] : '?';
            text[k] = 0;
        }
        __EXCEPT_PAGE_FAULT
        {
            snprintf( text, sizeof(text), "(unreadable)" );
        }
        __ENDTRY
        snprintf( line, sizeof(line), "what(): \"%s\"", text );
        line[sizeof(line) - 1] = 0;
        ft_out( line );
    }

    __TRY
    {
        const ULONG_PTR *q = (const ULONG_PTR *)obj;

        ft_where( where, sizeof(where), q[0] );
        snprintf( line, sizeof(line), "object: vftable %s, then %p %p %p %p %p", where,
                  (void *)q[1], (void *)q[2], (void *)q[3], (void *)q[4], (void *)q[5] );
    }
    __EXCEPT_PAGE_FAULT
    {
        snprintf( line, sizeof(line), "object %p unreadable", (void *)obj );
    }
    __ENDTRY
    line[sizeof(line) - 1] = 0;
    ft_out( line );

    if (!ctx) return;
    __TRY
    {
        ft_scan( calls, sizeof(calls), ctx->Rsp, (ULONG_PTR)NtCurrentTeb()->Tib.StackBase, 8 );
    }
    __EXCEPT_PAGE_FAULT
    {
        calls[0] = 0;
    }
    __ENDTRY
    snprintf( line, sizeof(line), "x64 calls on the throwing stack:%s", calls[0] ? calls : " none found" );
    line[sizeof(line) - 1] = 0;
    ft_out( line );
}

void madeira_fibertrace_dump( const EXCEPTION_RECORD *rec, const CONTEXT *ctx )
{
    struct ft_entry *e;
    char line[200], where[64];

    ft_cxx( rec, ctx );
    if (!ft_count() || InterlockedCompareExchange( &ft_dumped, 1, 0 )) return;
    __TRY
    {
        ft_where( where, sizeof(where), (ULONG_PTR)rec->ExceptionAddress );
    }
    __EXCEPT_PAGE_FAULT
    {
        snprintf( where, sizeof(where), "%p", rec->ExceptionAddress );
    }
    __ENDTRY
    e = ft_entry_of( NtCurrentTeb()->Tib.FiberData );
    snprintf( line, sizeof(line), "unhandled exception %08x at %s on %s%d; every fiber follows", (unsigned int)rec->ExceptionCode,
              where, e ? "fiber #" : "no traced fiber ", e ? (int)(e - ft_table) + 1 : 0 );
    line[sizeof(line) - 1] = 0;
    ft_out( line );
    ft_report( GetTickCount64(), TRUE );
}

void madeira_fibertrace_io( int what, LONG count )
{
    if (what >= 0 && what < FT_IO) InterlockedExchangeAdd( &ft_io[what], count );
}
/* madeira-bcd fiber trace end */

/* call the fiber initial function once we have switched stack */
static void CDECL start_fiber(void)
{
    struct fiber_data *fiber = NtCurrentTeb()->Tib.FiberData;
    LPFIBER_START_ROUTINE start = fiber->start;

    ft_after_switch( fiber );
    __TRY
    {
        start( fiber->param );
        ft_start_end( fiber, 0, FALSE );
        RtlExitUserThread( 1 );
    }
    __EXCEPT(UnhandledExceptionFilter)
    {
        ft_start_end( fiber, GetExceptionCode(), TRUE );
        TerminateThread( GetCurrentThread(), GetExceptionCode() );
    }
    __ENDTRY
}

static void init_fiber_context( struct fiber_data *fiber )
{
#ifdef __i386__
    fiber->context.Esp = (ULONG_PTR)fiber->stack_base - 4;
    fiber->context.Eip = (ULONG_PTR)start_fiber;
#elif defined(__arm64ec__)
    fiber->context.Rsp = (ULONG_PTR)fiber->stack_base;
    fiber->context.Rip = (ULONG_PTR)start_fiber;
#elif defined(__x86_64__)
    fiber->context.Rsp = (ULONG_PTR)fiber->stack_base - 0x28;
    fiber->context.Rip = (ULONG_PTR)start_fiber;
#elif defined(__arm__)
    fiber->context.Sp = (ULONG_PTR)fiber->stack_base;
    fiber->context.Pc = (ULONG_PTR)start_fiber;
#elif defined(__aarch64__)
    fiber->context.Sp = (ULONG_PTR)fiber->stack_base;
    fiber->context.Pc = (ULONG_PTR)start_fiber;
#endif
}

static void move_list( LIST_ENTRY *dest, LIST_ENTRY *src )
{
    LIST_ENTRY *head = src->Flink;
    LIST_ENTRY *tail = src->Blink;

    if (src != head)
    {
        dest->Flink = head;
        dest->Blink = tail;
        head->Blink = dest;
        tail->Flink = dest;
    }
    else InitializeListHead( dest );
}

static void relocate_thread_actctx_stack( ACTIVATION_CONTEXT_STACK *dest )
{
    ACTIVATION_CONTEXT_STACK *src = NtCurrentTeb()->ActivationContextStackPointer;

    C_ASSERT(sizeof(*dest) == sizeof(dest->ActiveFrame) + sizeof(dest->FrameListCache) +
                              sizeof(dest->Flags) + sizeof(dest->NextCookieSequenceNumber) +
                              sizeof(dest->StackId));

    dest->ActiveFrame = src->ActiveFrame;
    move_list( &dest->FrameListCache, &src->FrameListCache );
    dest->Flags = src->Flags;
    dest->NextCookieSequenceNumber = src->NextCookieSequenceNumber;
    dest->StackId = src->StackId;

    NtCurrentTeb()->ActivationContextStackPointer = dest;
}


/***********************************************************************
 *           CreateFiber   (kernelbase.@)
 */
LPVOID WINAPI DECLSPEC_HOTPATCH CreateFiber( SIZE_T stack, LPFIBER_START_ROUTINE start, LPVOID param )
{
    return CreateFiberEx( stack, 0, 0, start, param );
}


/***********************************************************************
 *           CreateFiberEx   (kernelbase.@)
 */
LPVOID WINAPI DECLSPEC_HOTPATCH CreateFiberEx( SIZE_T stack_commit, SIZE_T stack_reserve, DWORD flags,
                                               LPFIBER_START_ROUTINE start, LPVOID param )
{
    struct fiber_data *fiber;
    INITIAL_TEB stack;

    if (!(fiber = HeapAlloc( GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*fiber) )))
    {
        SetLastError( ERROR_NOT_ENOUGH_MEMORY );
        return NULL;
    }

    if (!set_ntstatus( RtlCreateUserStack( stack_commit, stack_reserve, 0, 1, 1, &stack )))
    {
        HeapFree( GetProcessHeap(), 0, fiber );
        return NULL;
    }

    fiber->stack_allocation = stack.DeallocationStack;
    fiber->stack_base = stack.StackBase;
    fiber->stack_limit = stack.StackLimit;
    fiber->param       = param;
    fiber->except      = (void *)-1;
    fiber->start       = start;
    fiber->flags       = flags;
    InitializeListHead( &fiber->actctx.stack_space.FrameListCache );
    fiber->actctx.stack_ptr = &fiber->actctx.stack_space;
    init_fiber_context( fiber );
    ft_created( fiber, stack_commit, stack_reserve );
    return fiber;
}


/***********************************************************************
 *           ConvertFiberToThread   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH ConvertFiberToThread(void)
{
    struct fiber_data *fiber = NtCurrentTeb()->Tib.FiberData;

    if (!NtCurrentTeb()->HasFiberData)
    {
        SetLastError( ERROR_ALREADY_THREAD );
        return FALSE;
    }
    ft_gone( fiber, FALSE );
    relocate_thread_actctx_stack( &NtCurrentTeb()->ActivationContextStack );
    NtCurrentTeb()->Tib.FiberData = NULL;
    NtCurrentTeb()->HasFiberData = FALSE;
    HeapFree( GetProcessHeap(), 0, fiber );
    return TRUE;
}


/***********************************************************************
 *           ConvertThreadToFiber   (kernelbase.@)
 */
LPVOID WINAPI /* DECLSPEC_HOTPATCH */ ConvertThreadToFiber( LPVOID param )
{
    return ConvertThreadToFiberEx( param, 0 );
}


/***********************************************************************
 *           ConvertThreadToFiberEx   (kernelbase.@)
 */
LPVOID WINAPI DECLSPEC_HOTPATCH ConvertThreadToFiberEx( LPVOID param, DWORD flags )
{
    struct fiber_data *fiber;

    if (NtCurrentTeb()->HasFiberData)
    {
        SetLastError( ERROR_ALREADY_FIBER );
        return NULL;
    }

    if (!(fiber = HeapAlloc( GetProcessHeap(), 0, sizeof(*fiber) )))
    {
        SetLastError( ERROR_NOT_ENOUGH_MEMORY );
        return NULL;
    }
    fiber->param            = param;
    fiber->except           = NtCurrentTeb()->Tib.ExceptionList;
    fiber->stack_base       = NtCurrentTeb()->Tib.StackBase;
    fiber->stack_limit      = NtCurrentTeb()->Tib.StackLimit;
    fiber->stack_allocation = NtCurrentTeb()->DeallocationStack;
    fiber->start            = NULL;
    fiber->flags            = flags;
    fiber->fls_slots        = NtCurrentTeb()->FlsSlots;
    relocate_thread_actctx_stack( &fiber->actctx.stack_space );
    NtCurrentTeb()->Tib.FiberData = fiber;
    NtCurrentTeb()->HasFiberData = TRUE;
    ft_converted( fiber );
    return fiber;
}


/***********************************************************************
 *           DeleteFiber   (kernelbase.@)
 */
void WINAPI DECLSPEC_HOTPATCH DeleteFiber( LPVOID fiber_ptr )
{
    struct fiber_data *fiber = fiber_ptr;

    if (!fiber) return;
    ft_gone( fiber, TRUE );
    if (fiber == NtCurrentTeb()->Tib.FiberData)
    {
        relocate_thread_actctx_stack( &NtCurrentTeb()->ActivationContextStack );
        HeapFree( GetProcessHeap(), 0, fiber );
        RtlExitUserThread( 1 );
    }
    RtlFreeUserStack( fiber->stack_allocation );
    RtlProcessFlsData( fiber->fls_slots, 3 );
    RtlFreeActivationContextStack( &fiber->actctx.stack_space );
    HeapFree( GetProcessHeap(), 0, fiber );
}


/***********************************************************************
 *           IsThreadAFiber   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH IsThreadAFiber(void)
{
    return NtCurrentTeb()->HasFiberData;
}


/***********************************************************************
 *           SwitchToFiber   (kernelbase.@)
 */
void WINAPI DECLSPEC_HOTPATCH SwitchToFiber( LPVOID fiber )
{
    struct fiber_data *new_fiber = fiber;
    struct fiber_data *current_fiber = NtCurrentTeb()->Tib.FiberData;

    ft_switch( current_fiber, new_fiber );
    current_fiber->except      = NtCurrentTeb()->Tib.ExceptionList;
    current_fiber->stack_limit = NtCurrentTeb()->Tib.StackLimit;
    current_fiber->fls_slots   = NtCurrentTeb()->FlsSlots;
    current_fiber->actctx.stack_ptr = NtCurrentTeb()->ActivationContextStackPointer;
    /* stack_allocation and stack_base never change */

    /* FIXME: should save floating point context if requested in fiber->flags */
    NtCurrentTeb()->Tib.FiberData     = new_fiber;
    NtCurrentTeb()->Tib.ExceptionList = new_fiber->except;
    NtCurrentTeb()->Tib.StackBase     = new_fiber->stack_base;
    NtCurrentTeb()->Tib.StackLimit    = new_fiber->stack_limit;
    NtCurrentTeb()->DeallocationStack = new_fiber->stack_allocation;
    NtCurrentTeb()->FlsSlots          = new_fiber->fls_slots;
    NtCurrentTeb()->ActivationContextStackPointer = new_fiber->actctx.stack_ptr;
    switch_fiber( &current_fiber->context, &new_fiber->context );
    ft_after_switch( current_fiber );
}


/***********************************************************************
 *           FlsAlloc   (kernelbase.@)
 */
DWORD WINAPI DECLSPEC_HOTPATCH FlsAlloc( PFLS_CALLBACK_FUNCTION callback )
{
    DWORD index;

    if (!set_ntstatus( RtlFlsAlloc( callback, &index ))) return FLS_OUT_OF_INDEXES;
    return index;
}


/***********************************************************************
 *           FlsFree   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH FlsFree( DWORD index )
{
    return set_ntstatus( RtlFlsFree( index ));
}


/***********************************************************************
 *           FlsGetValue   (kernelbase.@)
 */
PVOID WINAPI DECLSPEC_HOTPATCH FlsGetValue( DWORD index )
{
    void *data;

    if (!set_ntstatus( RtlFlsGetValue( index, &data ))) return NULL;
    SetLastError( ERROR_SUCCESS );
    return data;
}


/***********************************************************************
 *           FlsSetValue   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH FlsSetValue( DWORD index, PVOID data )
{
    return set_ntstatus( RtlFlsSetValue( index, data ));
}


/***********************************************************************
 * Thread pool
 ***********************************************************************/


/***********************************************************************
 *           CallbackMayRunLong   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH CallbackMayRunLong( TP_CALLBACK_INSTANCE *instance )
{
    return set_ntstatus( TpCallbackMayRunLong( instance ));
}


/***********************************************************************
 *           CreateThreadpool   (kernelbase.@)
 */
PTP_POOL WINAPI DECLSPEC_HOTPATCH CreateThreadpool( void *reserved )
{
    TP_POOL *pool;

    if (!set_ntstatus( TpAllocPool( &pool, reserved ))) pool = NULL;
    return pool;
}


/***********************************************************************
 *           CreateThreadpoolCleanupGroup   (kernelbase.@)
 */
PTP_CLEANUP_GROUP WINAPI DECLSPEC_HOTPATCH CreateThreadpoolCleanupGroup(void)
{
    TP_CLEANUP_GROUP *group;

    if (!set_ntstatus( TpAllocCleanupGroup( &group ))) return NULL;
    return group;
}


static void WINAPI tp_io_callback( TP_CALLBACK_INSTANCE *instance, void *userdata, void *cvalue, IO_STATUS_BLOCK *iosb, TP_IO *io )
{
    PTP_WIN32_IO_CALLBACK callback = *(void **)io;
    callback( instance, userdata, cvalue, RtlNtStatusToDosError( iosb->Status ), iosb->Information, io );
}


/***********************************************************************
 *           CreateThreadpoolIo   (kernelbase.@)
 */
PTP_IO WINAPI DECLSPEC_HOTPATCH CreateThreadpoolIo( HANDLE handle, PTP_WIN32_IO_CALLBACK callback,
                                                    PVOID userdata, TP_CALLBACK_ENVIRON *environment )
{
    TP_IO *io;
    if (!set_ntstatus( TpAllocIoCompletion( &io, handle, tp_io_callback, userdata, environment ))) return NULL;
    *(void **)io = callback; /* ntdll leaves us space to store our callback at the beginning of TP_IO struct */
    return io;
}


/***********************************************************************
 *           CreateThreadpoolTimer   (kernelbase.@)
 */
PTP_TIMER WINAPI DECLSPEC_HOTPATCH CreateThreadpoolTimer( PTP_TIMER_CALLBACK callback, PVOID userdata,
                                                          TP_CALLBACK_ENVIRON *environment )
{
    TP_TIMER *timer;

    if (!set_ntstatus( TpAllocTimer( &timer, callback, userdata, environment ))) return NULL;
    return timer;
}


/***********************************************************************
 *           CreateThreadpoolWait   (kernelbase.@)
 */
PTP_WAIT WINAPI DECLSPEC_HOTPATCH CreateThreadpoolWait( PTP_WAIT_CALLBACK callback, PVOID userdata,
                                                       TP_CALLBACK_ENVIRON *environment )
{
    TP_WAIT *wait;

    if (!set_ntstatus( TpAllocWait( &wait, callback, userdata, environment ))) return NULL;
    return wait;
}


/***********************************************************************
 *           CreateThreadpoolWork   (kernelbase.@)
 */
PTP_WORK WINAPI DECLSPEC_HOTPATCH CreateThreadpoolWork( PTP_WORK_CALLBACK callback, PVOID userdata,
                                                        TP_CALLBACK_ENVIRON *environment )
{
    TP_WORK *work;

    if (!set_ntstatus( TpAllocWork( &work, callback, userdata, environment ))) return NULL;
    return work;
}


/***********************************************************************
 *           TrySubmitThreadpoolCallback   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH TrySubmitThreadpoolCallback( PTP_SIMPLE_CALLBACK callback, PVOID userdata,
                                                           TP_CALLBACK_ENVIRON *environment )
{
    return set_ntstatus( TpSimpleTryPost( callback, userdata, environment ));
}


/***********************************************************************
 *           QueueUserWorkItem   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH QueueUserWorkItem( LPTHREAD_START_ROUTINE func, PVOID context, ULONG flags )
{
    return set_ntstatus( RtlQueueWorkItem( func, context, flags ));
}

/***********************************************************************
 *           SetThreadpoolStackInformation   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH SetThreadpoolStackInformation( PTP_POOL pool, PTP_POOL_STACK_INFORMATION stack_info )
{
    return set_ntstatus( TpSetPoolStackInformation( pool, stack_info ));
}

/***********************************************************************
 *           QueryThreadpoolStackInformation   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH QueryThreadpoolStackInformation( PTP_POOL pool, PTP_POOL_STACK_INFORMATION stack_info )
{
    return set_ntstatus( TpQueryPoolStackInformation( pool, stack_info ));
}
