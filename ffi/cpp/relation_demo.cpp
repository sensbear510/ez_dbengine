#include <iostream>
#include <vector>
#include "ez_dbengine.hpp"

int main() {
    // 1. Initialize global Relation Subsystem Manager
    ez::EzRelationManager::init();

    try {
        // 2. Open physical EBF datasets (Caller retains lifetime ownership of EBF handles)
        ez::EzDatabase dbCustomer = ez::EzDatabase::open_table("customer.ebf");
        ez::EzDatabase dbOrders   = ez::EzDatabase::open_table("orders.ebf");

        u64 ebfs[] = { dbCustomer.get_handle(), dbOrders.get_handle() };

        // 3. Define view field projection nodes
        EZ_RL_NODE_DESC nodes[] = {
            { 0, "CUST_ID",  "CUSTOMER_ID"  },
            { 0, "NAME",     "CUSTOMER_NAME"},
            { 1, "ORDER_NO", "ORDER_NUMBER" },
            { 1, "AMOUNT",   "ORDER_AMOUNT" }
        };

        // 4. Define foreign key links (Supports single & composite keys)
        EZ_RL_LINK_DESC links[] = {
            {
                0,                          // Parent EBF Index in ebfs array
                1,                          // Child EBF Index in ebfs array
                1,                          // Foreign Key Field Count (1 for Single, >1 for Composite)
                { 0 },                      // Parent FK Field Offsets in payload
                { 10 },                     // Parent FK Field Lengths in bytes
                "TAG_CUST_ID"               // Target Child EDX Index Tag Name
            }
        };

        // 5. Assemble the declarative view descriptor
        EZ_RL_VIEW_DESC view_desc{};
        view_desc.relation_name = "CustomerOrdersView";
        view_desc.join_mode     = EZ_RL_JOIN_LEFT; // Choose EZ_RL_JOIN_LEFT or EZ_RL_JOIN_INNER
        view_desc.h_ebf_array   = ebfs;
        view_desc.ebf_count     = 2;
        view_desc.nodes         = nodes;
        view_desc.node_count    = 4;
        view_desc.links         = links;
        view_desc.link_count    = 1;

        // 6. One-shot build relation view (RAII manages h_rel, auto-frees internal memory on failure)
        ez::EzRelationView relView = ez::EzRelationView::build_view(view_desc);

        if (relView.is_valid()) {
            std::cout << "Relation View built successfully! Handle: " << relView.get_handle() << std::endl;

            // 7. Export relation view layout definition to .ERL file
            ez::EzRelationView::save_erl_file(view_desc, "customer_orders.erl");

            // 8. Retrieve stitched record vector payload
            uint8_t buffer[1024] = {0};
            uint32_t actualCount = 0;
            if (relView.get_record_vector(buffer, 10, &actualCount)) {
                std::cout << "Successfully fetched " << actualCount << " stitched records!" << std::endl;
            }
        }

        // 9. Resource Teardown Boundaries upon exiting scope:
        //    - relView destructor automatically calls ez_rl_destroy_view(h_rel)
        //    - dbCustomer and dbOrders destructors automatically call ez_dbclose()
        //    Strictly adheres to resource ownership boundaries with zero memory leaks.

    } catch (const std::exception& e) {
        std::cerr << "Exception: " << e.what() << std::endl;
    }

    // 10. Clean up global Relation Subsystem Manager
    ez::EzRelationManager::cleanup();
    return 0;
}