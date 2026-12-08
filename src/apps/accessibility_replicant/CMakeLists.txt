RunnableAddOn(AccessibilityReplicant
	SOURCES
	AccessibilityReplicant.cpp
	LIBS shared localestub media2
	RDEF AccessibilityReplicant.rdef
)
UsePrivateHeaders(AccessibilityReplicant app interface shared)
DoCatalogs("x-vnd.vos-AccessibilityReplicant" apps/accessibility_replicant)
