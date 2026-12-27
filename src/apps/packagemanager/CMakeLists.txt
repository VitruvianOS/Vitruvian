Application(PackageManager
	SOURCES
	AptBackend.cpp
	AptLogView.cpp
	ChangeSummaryWindow.cpp
	FilterView.cpp
	MainWindow.cpp
	PackageErrors.cpp
	PackageInfo.cpp
	PackageInfoView.cpp
	PackageListView.cpp
	PackageManagerApp.cpp
	PackageRow.cpp
	PackageWorker.cpp
	RepositoriesView.cpp
	SourceEditDialog.cpp
	SystemUpdates.cpp
	WorkStatusView.cpp
	LIBS shared tracker localestub vpackage apt-pkg
	RDEF PackageManager.rdef
)
UsePrivateHeaders(PackageManager app interface shared storage tracker)
DoCatalogs("x-vnd.vos-PackageManager" apps/packagemanager)
