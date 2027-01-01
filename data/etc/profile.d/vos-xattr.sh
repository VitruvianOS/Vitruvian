# Copyright 2026, Dario Casalinuovo. All rights reserved.
#
# File attributes (icons, MIME type, app data) live in user.beos.* xattrs;
# keep them when copying interactively.
case $- in
	*i*) alias cp='cp --preserve=xattr' ;;
esac
