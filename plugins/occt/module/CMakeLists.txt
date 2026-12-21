set(classes
  vtkF3DOCCTReader
  vtkF3DFCStdReader
  )

vtk_module_add_module(f3d::vtkextOCCT
  NO_INSTALL
  FORCE_STATIC
  CLASSES ${classes}
  SOURCES F3DOCCTShapeConverter.cxx F3DOCCTShapeDistance.cxx
  PRIVATE_HEADERS F3DOCCTShapeConverter.h F3DOCCTShapeDistance.h)

vtk_module_include(f3d::vtkextOCCT
  PRIVATE
    $<BUILD_INTERFACE:${OpenCASCADE_INCLUDE_DIR}>
    $<BUILD_INTERFACE:${F3D_SOURCE_DIR}/vtkext/private/module>)

set(_occt_link_libs "${OpenCASCADE_LIBRARIES}")
if(OpenCASCADE_Draw_LIBRARIES)
  # Exclude Draw: libTKDraw registers Tcl_Exit(0) in Draw_Interpretor's destructor, masking error exit codes
  list(REMOVE_ITEM _occt_link_libs ${OpenCASCADE_Draw_LIBRARIES})
endif()
if(CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
  # Static linking of recursively dependent libs is very complex with OCCT, this simplify it
  set(_occt_link_libs "$<LINK_GROUP:RESCAN,${_occt_link_libs}>")
endif()

vtk_module_link(f3d::vtkextOCCT PRIVATE "${_occt_link_libs}")

vtk_module_set_properties(f3d::vtkextOCCT CXX_STANDARD 20)

if(F3D_PLUGIN_OCCT_COLORING_SUPPORT)
  vtk_module_definitions(f3d::vtkextOCCT
    PRIVATE F3D_PLUGIN_OCCT_XCAF)
endif()
