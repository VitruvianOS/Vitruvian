RunnableAddOn(
	OpenTargetFolder

	SOURCES
	opentargetfolder.cpp

	LIBS be tracker

	RDEF opentargetfolder.rdef
)
set_target_properties(OpenTargetFolder PROPERTIES PREFIX "" SUFFIX "")

UsePrivateHeaders(OpenTargetFolder tracker shared interface storage support)
