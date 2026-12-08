#include <assert.h>
#include <jansson.h>
#include "fleet.h"

/* La vue d'une station doit distinguer ses propres événements
 * de ceux des autres stations, tout en conservant les totaux. */
int main(void)
{
	const char *texte =
		"{\"reporting\":3,\"watched\":4,\"events\":[{\"family\":\"position\","
		"\"label\":\"position\",\"cause\":\"test\",\"level\":\"warning\","
		"\"count\":2,\"total\":4,\"sources\":[],\"mountpoints\":[\"BASE1\",\"BASE2\"]}]}";
	json_t *fleet = json_loads(texte, 0, nullptr);
	assert(fleet);
	const char *stations[] = {"BASE2", "BASE3"};
	for (size_t i = 0; i < 2; i++) {
		json_t *vue = mh_fleet_station_context(fleet, stations[i]);
		assert(vue);
		assert(json_integer_value(json_object_get(vue, "reporting")) == 3);
		assert(json_integer_value(json_object_get(vue, "watched")) == 4);
		json_t *events = json_object_get(vue, "events");
		assert(json_array_size(events) == 1);
		json_t *event = json_array_get(events, 0);
		assert(json_object_get(event, "includes_you") == json_boolean(i == 0));
		assert(json_integer_value(json_object_get(event, "count")) == 2);
		assert(json_object_get(event, "mountpoints") == nullptr);
		json_decref(vue);
	}
	json_decref(fleet);
	return 0;
}
