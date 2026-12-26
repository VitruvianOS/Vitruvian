/*
 * Endpoints of other programs and of hardware, as the roster finds them in the graph.
 */
#ifndef _MIDI_FOREIGN_H
#define _MIDI_FOREIGN_H

#include <media2/MediaGraph.h>


class BMidiEndpoint;


// The graph port behind a remote endpoint, or NULL for a local one.
const BMediaGraph::ForeignPort* midi2_foreign_port(const BMidiEndpoint* endpoint);


#endif
