/**
 * @file fsshadermgrmembers.h
 * @brief The fork's LLShaderMgr members, kept out of llshadermgr.h. That header includes this file once, as the last
 * thing in the LLShaderMgr class body, just before its closing brace. No include guard: it is only ever
 * included there, inside the class, so it must not be included anywhere else.
 *
 * $LicenseInfo:firstyear=2026&license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
 * Copyright (C) 2026, Trish
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * The Phoenix Firestorm Project, Inc., 1831 Oakwood Drive, Fairmont, Minnesota 56031-3225 USA
 * http://www.firestormviewer.org
 * $/LicenseInfo$
 */

// Included inside class LLShaderMgr (llshadermgr.h), once, at the end of the class body: no include guard.

public:
    // Parallel shader compile (FSPerfParallelShaderCompile).
    // fsRunBatched() runs one load phase with every compile and link submitted to the driver
    // up front (GL_KHR_parallel_shader_compile), and reads the results once at the end.
    // A program that fails in the batch is built again on its own the classic way (with its shader
    // level fallback). Only if that fails too, or a shared object fails, are the phase's programs
    // unloaded and the phase run again the classic way, so the fallback and error logging are the
    // original ones.
    bool fsRunBatched(const std::function<bool()>& load_phase);
    bool fsIsBatching() const { return mFSBatching; }
    // A program the phase can do without: fsCreateOptional() submits it to the open batch with the others (outside
    // one it is built at once), fsFinishOptional() waits for it, near the end of the phase, and says whether it
    // built. A failure is the caller's to handle and doesn't load the phase again.
    bool fsCreateOptional(LLGLSLShader* shader);
    bool fsFinishOptional(LLGLSLShader* shader);
    // Called by LLGLSLShader while a batch is open
    void fsAddPendingProgram(LLGLSLShader* shader);
    void fsForgetPendingProgram(LLGLSLShader* shader);
    bool fsResolvePendingProgram(LLGLSLShader* shader);
    void fsNoteProgramCreated(LLGLSLShader* shader, bool from_cache);
    bool fsCheckLinkStatus(GLuint program);
    bool fsBatchShaderObject(GLenum error, GLuint ret); // loadShaderFile(): true when the object joins the open batch
    // Load timing: call fsBeginLoadStats() at the start of a full shader load and
    // fsEndLoadStats() at the end; the end call writes one log line.
    void fsBeginLoadStats(bool parallel_requested);
    void fsEndLoadStats();
    // The manager, or null before it is made and after it is gone (instance() stops the viewer then)
    static LLShaderMgr* fsInstanceOrNull() { return sInstance; }

    // The GPU-driven rigged draws: the key in mVertexShaderObjects of avatar/objectSkinV.glsl compiled with
    // FS_GDD_RIGGED (LLViewerShaderMgr::loadBasicShaders), attached instead of it for LLShaderFeatures::mFSGDDSkinning
    static constexpr const char* FS_GDD_SKIN_OBJECT = "avatar/objectSkinV.glsl#FS_GDD_RIGGED";

    // Shader reload reuse (FSPerfShaderReuse). Before a reload unloads the programs, fsRetireProgramsForReuse()
    // takes each linked program away from its LLGLSLShader and keeps it under its reuse key: the program hash
    // without the global defines. createShader() then asks fsReuseOrLoadCached(): a program whose key comes out
    // the same takes its old linked program back, with no compile and no binary cache load, unless a global
    // define that changed since can reach it (fsGlobalsReach: the defines every shader object gets, and those
    // the shared objects it had linked mention). fsDeleteRetiredPrograms() deletes what nothing took back, at the
    // end of the load. A change to any shader file (the source version) drops every kept program first.
    void fsRetireProgramsForReuse(bool enabled, const LLUUID& source_version);
    void fsDeleteRetiredPrograms();
    bool fsReuseOrLoadCached(LLGLSLShader* shader); // createShader(): true when the program is linked already
    struct FSRetiredProgram
    {
        GLuint mProgram = 0;
        // the shader objects it had linked: their name, and the file (which shader class) each was read from
        std::vector<std::pair<std::string, std::string>> mSharedFiles;
        // Loaded from the binary cache: what it linked isn't known. Any changed global define counts.
        bool mFilesUnknown = false;
    };
    // Programs kept by the last load, by handle: their objects were detached when they were kept, so what they
    // linked is carried over from there to the next reload
    std::map<GLuint, FSRetiredProgram> mFSKeptPrograms;
    // loadShaderFile: the file each object of this load was read from, by handle and by name. A setting can pick
    // another shader class for a shared object (RenderScreenSpaceReflections, RenderReflectionsEnabled) without
    // the object's name, or the program's key, changing.
    void fsNoteObjectFile(const std::string& name, const std::string& path, GLuint object);
    std::map<GLuint, std::string> mFSObjectPath;
    std::map<std::string, std::string> mFSObjectPathByName;
    std::map<LLUUID, FSRetiredProgram> mFSRetiredPrograms;
    std::map<std::string, std::string> mFSRetiredGlobals;   // the global defines the kept programs were built with
    std::vector<std::string> mFSChangedGlobals;             // those that differ now, worked out at the first reuse
    bool mFSChangedGlobalsKnown = false;
    std::map<std::string, std::vector<std::string>> mFSFileWords; // per shared object name: the words in its files, sorted
    const std::vector<std::string>& fsFileWords(const std::string& name);
    bool fsGlobalsReach(const FSRetiredProgram& retired);
    LLUUID mFSReuseSourceVersion;
    U32 mFSProgramsReused = 0;
    U32 mFSProgramsNotReused = 0;               // had a kept program, but a changed global define or shader class reaches it
    F64 mFSCacheLoadSeconds = 0.0;              // time spent in loadCachedProgramBinary in this load

    // The binary cache's index (shaderdata.llsd) is written at the end of a shader load (persistShaderCacheMetadata).
    // A program built after that (the tiled sun light's class programs, built at their first use) saved its binary
    // but stayed out of the index, so it was compiled again at every launch: seconds of a frozen first frame.
    // saveCachedProgramBinary marks the index dirty; fsPersistCacheIndexIfDirty() writes it on the disk thread once
    // nothing was saved for a few seconds. The end of a load, which wrote it, marks it clean.
    F64 mFSCacheIndexDirtySince = 0.0;          // 0 clean, else when the last binary was saved
    void fsPersistCacheIndexIfDirty();

    // Shader load timing (logged with the FSShaderLoad line): per program, the main thread's time to submit it
    // (reading files, glShaderSource, glCompileShader, glLinkProgram calls), the time the driver took to finish
    // it after that, and the main thread's time to resolve it (link status, uniforms); per batched phase, the
    // submit, the wait for the shared objects and the wait for the programs.
    struct FSProgramTiming
    {
        std::string mName;
        F64 mStart = 0.0;
        F64 mSubmitted = 0.0;
        F32 mSubmitMs = 0.f;
        F32 mWaitMs = 0.f;
        F32 mResolveMs = 0.f;
        bool mWaited = false;   // the main thread blocked on it (nothing else had finished)
    };
    std::map<const LLGLSLShader*, FSProgramTiming> mFSTimingOpen;
    std::vector<FSProgramTiming> mFSTimings;
    std::vector<std::string> mFSPhaseTimings;
    void fsTimingStart(const LLGLSLShader* shader);
    void fsTimingSubmitted(const LLGLSLShader* shader);
    void fsTimingResolved(const LLGLSLShader* shader, F64 done, F64 resolved, bool waited);

    // Parallel shader compile state
    bool mFSParallelRequested = false;          // FSPerfParallelShaderCompile, set per load
    bool mFSBatching = false;                   // a batch is open: compiles are not checked yet
    bool mFSBatchFailed = false;
    std::vector<GLuint> mFSPendingObjects;      // shared objects (loadBasicShaders) to check
    std::vector<LLGLSLShader*> mFSPendingPrograms; // linked, not yet resolved
    std::vector<LLGLSLShader*> mFSBatchPrograms;   // every program created in the batch
    std::set<const LLGLSLShader*> mFSOptionalPrograms; // of those, the ones whose failure isn't the phase's
    U32 mFSProgramsCompiled = 0;
    U32 mFSProgramsCached = 0;
    U32 mFSObjectsCompiled = 0;
    U32 mFSBatchRetries = 0;
    U32 mFSProgramRetries = 0;                  // programs that failed in a batch and were built again on their own
    F64 mFSLoadStart = 0.0;
    std::map<std::string, std::string> mFSLastGlobalDefines;
